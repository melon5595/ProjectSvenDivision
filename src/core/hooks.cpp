#include "core/hooks.h"
#include "adapters/isac_router.h"
#include "adapters/server_bridge.h"
#include "adapters/system_ui_router.h"
#include "core/cvars.h"
#include "core/i18n.h"
#include "core/plugin.h"
#include "core/vanilla_hud.h"
#include "data/scoreboard_tracker.h"
#include "data/textmsg_hook.h"
#include "data/usermsg_hook.h"
#include "data/weapon_selector.h"
#include "data/weapon_tracker.h"
#include "data/world_tracker.h"
#include "render/config_menu.h"
#include "render/ui_host.h"
#include "render/world_vfx_renderer.h"

#include <cl_entity.h>
#include <cvardef.h>
#include <entity_state.h>
#include <keydefs.h>
#include <net_api_svengine.h>
#include <r_studioint.h>
#include <ref_params.h>
#include <usercmd.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace sdiv {

namespace {

std::string g_lastLevelName;
int g_lastProtoSent = -1; // -1=unknown, 0=off, 1=on (drives instant hot-toggle via .sdiv_hello)

float NormalizeAngleDelta(float delta) {
    while (delta > 180.0f) delta -= 360.0f;
    while (delta < -180.0f) delta += 360.0f;
    return delta;
}

float Dot3(const float a[3], const float b[3]) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

void Hook_HUD_Init() {
    if (g_exportfuncs.HUD_Init) {
        g_exportfuncs.HUD_Init();
    }
    SetConsoleReady(true);
    RegisterCvarsAndCommands();
    InitI18n();
    Log("HUD_Init ok. Registering UserMsg/HudText hooks, VanillaHudSuppressor, and UiHost...\n");
    InstallUserMsgHooks();
    InstallTextMsgHooks();
    ScoreboardTracker::Instance().InstallHooks();
    InitVanillaHudSuppressor();
    UiHost::Instance().Initialize();
}

int Hook_HUD_VidInit() {
    int res = g_exportfuncs.HUD_VidInit ? g_exportfuncs.HUD_VidInit() : 1;
    // Ensure our UserMsg hooks (ShowMenu / HudText / TextMsg / SayText / VoteMenu) stay ahead of
    // plugins that hook after our HUD_Init (e.g. CaptionMod when placed earlier in plugins.lst).
    PromoteUserMsgHooksIfNeeded();
    PromoteTextMsgHooksIfNeeded();
    ResetUserMsgState();
    ResetTextMsgState();
    UiHost::Instance().OnVidInit();
    WorldVfxRenderer::Instance().OnVidInit();
    return res;
}

void Hook_HUD_Frame(double time) {
    static bool s_promotedOnce = false;
    if (!s_promotedOnce) {
        s_promotedOnce = true;
        PromoteUserMsgHooksIfNeeded();
        PromoteTextMsgHooksIfNeeded();
    }
    auto& state = GetHudState();
    int w = 0, h = 0;
    if (g_pMetaHookAPI) {
        g_pMetaHookAPI->GetVideoMode(&w, &h, nullptr, nullptr);
        if (w > 0 && h > 0) {
            state.screenWidth = w;
            state.screenHeight = h;
        }
    }

    float dt = static_cast<float>(time);
    if (dt < 0.0001f || dt > 0.25f) {
        dt = 0.016f;
    }
    state.deltaTime = dt;
    state.elapsedTime += static_cast<double>(dt);

    // Smoothly decay trailing health & armor damage bars after a brief hold
    if (state.trailingHealth > static_cast<float>(state.health)) {
        float sinceHit = static_cast<float>(state.elapsedTime) - state.lastDamageTime;
        if (sinceHit > 0.22f) {
            float gap = state.trailingHealth - static_cast<float>(state.health);
            float drop = (std::max)(68.0f, gap * 3.0f) * dt;
            state.trailingHealth = (std::max)(static_cast<float>(state.health), state.trailingHealth - drop);
        }
    } else {
        state.trailingHealth = static_cast<float>(state.health);
    }

    if (state.trailingArmor > static_cast<float>(state.armor)) {
        double sinceArmorHit = state.elapsedTime - state.lastArmorHitAt;
        if (sinceArmorHit > 0.22) {
            float gap = state.trailingArmor - static_cast<float>(state.armor);
            float drop = (std::max)(68.0f, gap * 3.0f) * dt;
            state.trailingArmor = (std::max)(static_cast<float>(state.armor), state.trailingArmor - drop);
        }
    } else {
        state.trailingArmor = static_cast<float>(state.armor);
    }

    // Detect map changes (changelevel / map / listen-server reload) even when HUD_VidInit is not re-invoked
    if (g_engfuncs.pfnGetLevelName) {
        const char* curLvl = g_engfuncs.pfnGetLevelName();
        std::string lvlStr = curLvl ? curLvl : "";
        if (!lvlStr.empty() && lvlStr != g_lastLevelName) {
            bool wasInMap = !g_lastLevelName.empty();
            g_lastLevelName = lvlStr;
            if (wasInMap) {
                g_lastProtoSent = -1;
                ResetUserMsgState();
                ResetTextMsgState();
                UiHost::Instance().OnMapChange();
            }
        }
    }

    UpdateWeaponTracker();
    WeaponSelector::Instance().Update(state.elapsedTime, dt);
    IsacRouter::Instance().Update(state.elapsedTime);
    ServerBridge::Instance().Update(state.elapsedTime, dt);
    SystemUiRouter::Instance().Update(state.elapsedTime, dt);
    WorldTracker::Instance().Update(state.elapsedTime, dt);

    // Prune expired bottom-left pickup feed rows
    if (!state.pickups.empty()) {
        state.pickups.erase(
            std::remove_if(state.pickups.begin(), state.pickups.end(),
                           [now = state.elapsedTime](const PickupEntry& e) { return e.expireAt <= now; }),
            state.pickups.end());
    }

    // Poll network latency / packet loss at 4 Hz for the PING tactical slot
    // NOTE: SvEngine 8948/10257 uses 104-byte net_status_svengine_t (larger than 72-byte HL1 net_status_t)!
    static double nextNetPoll = 0.0;
    if (state.elapsedTime < nextNetPoll - 1.0) {
        nextNetPoll = 0.0;
    }
    if (state.inGame && state.elapsedTime >= nextNetPoll) {
        nextNetPoll = state.elapsedTime + 0.25;
        if (g_engfuncs.pNetAPI && g_engfuncs.pNetAPI->Status) {
            const bool isSvEngine = (!g_pMetaHookAPI) || (g_pMetaHookAPI->GetEngineType() == ENGINE_SVENGINE);
            if (isSvEngine) {
                struct {
                    net_status_svengine_t ns{};
                    unsigned char guardPad[128]{};
                } buf{};
                auto fnStatus = reinterpret_cast<net_api_status_svengine_func_t>(g_engfuncs.pNetAPI->Status);
                fnStatus(&buf.ns);
                if (buf.ns.connected) {
                    state.pingMs = std::clamp(static_cast<int>(std::lround(buf.ns.latency * 1000.0)), 0, 999);
                    state.packetLoss = std::clamp(buf.ns.packet_loss, 0, 100);
                } else {
                    state.pingMs = 0;
                    state.packetLoss = 0;
                }
            } else {
                struct {
                    net_status_t ns{};
                    unsigned char guardPad[128]{};
                } buf{};
                g_engfuncs.pNetAPI->Status(&buf.ns);
                if (buf.ns.connected) {
                    state.pingMs = std::clamp(static_cast<int>(std::lround(buf.ns.latency * 1000.0)), 0, 999);
                    state.packetLoss = std::clamp(buf.ns.packet_loss, 0, 100);
                } else {
                    state.pingMs = 0;
                    state.packetLoss = 0;
                }
            }
        }
    }

    // Hot-toggle sync: whenever sdiv_enable / sdiv_bridge changes at runtime,
    // immediately update sdiv_proto_ver AND notify any Open Bridge server via pfnServerCmd
    // (direct clc_stringcmd, never dropped by client command filter!) so vanilla SC and
    // Server Bridge HUDs switch cleanly in 0ms with zero reconnect!
    const bool wantProto = IsBridgeEnabled();
    if (auto* pv = GetCvars().protoVer) {
        const float wantVal = wantProto ? 2.0f : 0.0f;
        if (pv->value != wantVal && g_engfuncs.Cvar_SetValue) {
            g_engfuncs.Cvar_SetValue("sdiv_proto_ver", wantVal);
        }
    }
    const int wantState = wantProto ? 1 : 0;
    if (state.inGame && g_lastProtoSent != wantState) {
        const bool hadPrevious = (g_lastProtoSent != -1);
        g_lastProtoSent = wantState;
        if (hadPrevious) {
            const char* helloCmd = wantProto ? ".sdiv_hello 2\n" : ".sdiv_hello 0\n";
            if (g_engfuncs.pfnServerCmd) {
                g_engfuncs.pfnServerCmd(helloCmd);
            } else if (g_engfuncs.pfnClientCmd) {
                g_engfuncs.pfnClientCmd(helloCmd);
            }
            Log("Bridge hot-toggle -> sent %s", helloCmd);
            if (!wantProto) {
                ServerBridge::Instance().SetDisconnected();
            }
        }
    }

    SyncEccoCreditsVisibility();

    if (g_exportfuncs.HUD_Frame) {
        g_exportfuncs.HUD_Frame(time);
    }
}

void Hook_V_CalcRefdef(ref_params_t* pparams) {
    if (g_exportfuncs.V_CalcRefdef) {
        g_exportfuncs.V_CalcRefdef(pparams);
    }
    if (!pparams || pparams->nextView != 0) {
        return;
    }

    auto& state = GetHudState();
    state.inGame = true;
    state.paused = (pparams->paused != 0);
    state.intermission = (pparams->intermission != 0);
    ScoreboardTracker::Instance().SetIntermission(state.intermission);

    bool isSpec = (pparams->spectator != 0);
    if (g_engfuncs.GetLocalPlayer) {
        if (cl_entity_t* local = g_engfuncs.GetLocalPlayer()) {
            if (local->curstate.iuser1 != 0) {
                isSpec = true;
                state.spectatorMode = local->curstate.iuser1;
                if (local->curstate.iuser2 >= 1 && local->curstate.iuser2 <= 32) {
                    state.spectatorTarget = local->curstate.iuser2;
                }
            } else if (!isSpec) {
                state.spectatorMode = 0;
                state.spectatorTarget = 0;
            }
            if (!isSpec && g_engfuncs.pfnGetPlayerInfo && local->index >= 1 && local->index <= 32) {
                hud_player_info_t info{};
                g_engfuncs.pfnGetPlayerInfo(local->index, &info);
                if (info.spectator != 0) {
                    isSpec = true;
                }
            }
        }
    }
    state.spectator = isSpec;
    // Hide combat HUD (vitals + reticle) when spectating, dead, or HIDEHUD_ALL (4) / HIDEHUD_HEALTH (8)
    const bool hideByFlags = (state.hideHud & ((1 << 2) | (1 << 3))) != 0;
    state.hideCombatHud = isSpec || (state.health <= 0) || hideByFlags;
    state.isThirdPerson = g_exportfuncs.CL_IsThirdPerson ? (g_exportfuncs.CL_IsThirdPerson() != 0) : false;

    if (pparams->viewport[2] > 0 && pparams->viewport[3] > 0) {
        state.screenWidth = pparams->viewport[2];
        state.screenHeight = pparams->viewport[3];
    }

    for (int i = 0; i < 3; ++i) {
        state.viewOrg[i] = pparams->vieworg[i];
        state.viewForward[i] = pparams->forward[i];
        state.viewRight[i] = pparams->right[i];
        state.viewUp[i] = pparams->up[i];
    }

    if (state.hasAngles) {
        state.deltaPitch = NormalizeAngleDelta(pparams->viewangles[0] - state.prevViewAngles[0]);
        state.deltaYaw = NormalizeAngleDelta(pparams->viewangles[1] - state.prevViewAngles[1]);
    } else {
        state.deltaPitch = 0.0f;
        state.deltaYaw = 0.0f;
        state.hasAngles = true;
    }

    state.prevViewAngles[0] = pparams->viewangles[0];
    state.prevViewAngles[1] = pparams->viewangles[1];
    state.prevViewAngles[2] = pparams->viewangles[2];
    state.viewAngles[0] = pparams->viewangles[0];
    state.viewAngles[1] = pparams->viewangles[1];
    state.viewAngles[2] = pparams->viewangles[2];

    state.localVelForward = Dot3(pparams->simvel, pparams->forward);
    state.localVelRight = Dot3(pparams->simvel, pparams->right);
    state.localVelUp = Dot3(pparams->simvel, pparams->up);
    state.horizontalSpeed = std::hypot(pparams->simvel[0], pparams->simvel[1]);

    // Ground / water / bhop jump takeoff tracking (drives SPD acceleration tint & hand-saver AutoJump)
    const bool nowOnGround = (pparams->onground != 0);
    state.waterLevel = pparams->waterlevel;
    if (state.prevOnGround && !nowOnGround && pparams->simvel[2] > 60.0f) {
        if ((state.elapsedTime - state.lastJumpAt) <= 1.65) {
            state.jumpSpeedDelta = state.horizontalSpeed - state.lastJumpSpeed;
        } else {
            state.jumpSpeedDelta = 0.0f;
        }
        state.lastJumpSpeed = state.horizontalSpeed;
        state.lastJumpAt = state.elapsedTime;
    }
    state.prevOnGround = nowOnGround;
    state.onGround = nowOnGround;
}

void Hook_HUD_PostRunCmd(local_state_t* from, local_state_t* to, usercmd_t* cmd, int runfuncs, double time, unsigned int random_seed) {
    if (g_exportfuncs.HUD_PostRunCmd) {
        g_exportfuncs.HUD_PostRunCmd(from, to, cmd, runfuncs, time, random_seed);
    }
    if (to) {
        const auto& state = GetHudState();
        int id = state.weaponId;
        if (id >= 0 && id < 64) {
            NotifyPredictionReload(to->weapondata[id].m_fInReload != 0);
        }
    }
}

void Hook_HUD_TxferPredictionData(entity_state_t* ps, const entity_state_t* pps,
                                  clientdata_t* pcd, const clientdata_t* ppcd,
                                  weapon_data_t* wd, const weapon_data_t* pwd) {
    auto& state = GetHudState();
    if (pps) {
        state.moveType = pps->movetype;
        if (pps->iuser1 != 0) {
            state.spectatorMode = pps->iuser1;
            state.spectatorTarget = (pps->iuser2 >= 1 && pps->iuser2 <= 32) ? pps->iuser2 : 0;
        }
    }
    if (ppcd) {
        state.onGround = (ppcd->flags & (1 << 9)) != 0; // FL_ONGROUND
        state.waterLevel = ppcd->waterlevel;
    }
    if (pwd) {
        WeaponSelector::Instance().SyncPredictionWeapons(pwd);
        int id = state.weaponId;
        if (id >= 1 && id < 256) {
            NotifyPredictionReload(pwd[id].m_fInReload != 0);
        }
    }
    if (g_exportfuncs.HUD_TxferPredictionData) {
        g_exportfuncs.HUD_TxferPredictionData(ps, pps, pcd, ppcd, wd, pwd);
    }
}

int Hook_HUD_Key_Event(int down, int keynum, const char* pszCurrentBinding) {
    if (ConfigMenu::Instance().HandleKeyEvent(down, keynum)) {
        return 0;
    }
    if (ScoreboardTracker::Instance().IsVisible()) {
        if (keynum == K_MOUSE2 && down && !ScoreboardTracker::Instance().IsPointerMode()) {
            ScoreboardTracker::Instance().SetPointerMode(true);
            return 0;
        }
        if (ScoreboardTracker::Instance().IsPointerMode()) {
            if (keynum == K_ESCAPE && down) {
                ScoreboardTracker::Instance().CloseAll();
                UiHost::Instance().CloseScoreboardContext();
                return 0;
            }
            if (keynum == K_MOUSE1 || keynum == K_MOUSE2) {
                UiHost::Instance().HandleScoreboardMouseClick(keynum == K_MOUSE2, down != 0);
                return 0;
            }
            if (keynum == K_MWHEELUP && down) {
                ScoreboardTracker::Instance().ScrollRows(-2);
                return 0;
            }
            if (keynum == K_MWHEELDOWN && down) {
                ScoreboardTracker::Instance().ScrollRows(2);
                return 0;
            }
        }
    }
    if (UiHost::Instance().IsTextMenuMouseActive()) {
        if (keynum == K_MOUSE1) {
            UiHost::Instance().HandleTextMenuMouseClick(down != 0);
            return 0;
        }
        if (keynum == K_MOUSE2 || keynum == K_ALT) {
            return 0;
        }
    }
    const bool hasCustomMenu = IsTextMenuEnabled() && SystemUiRouter::Instance().IsMenuDisplayed();
    const bool hasCustomVote = IsVoteEnabled() && SystemUiRouter::Instance().IsVoteDisplayed();
    if ((hasCustomMenu || hasCustomVote) && keynum == K_ALT) {
        return 0; // Swallow Alt (+strafe) cleanly ONLY while CTextMenu / Vote Card is displayed
    }
    if (IsVoteEnabled()) {
        if (SystemUiRouter::Instance().HandleVoteKeyEvent(down, keynum, pszCurrentBinding)) {
            return 0;
        }
    } else if (SystemUiRouter::Instance().ShouldPassKeyToVanillaVote(down, keynum, pszCurrentBinding)) {
        // Pass 1/2 straight through to vanilla CVotePopup without WeaponSelector stealing the key!
        return g_exportfuncs.HUD_Key_Event ? g_exportfuncs.HUD_Key_Event(down, keynum, pszCurrentBinding) : 1;
    }
    if (IsTextMenuEnabled()) {
        if (SystemUiRouter::Instance().HandleMenuKeyEvent(down, keynum, pszCurrentBinding)) {
            return 0;
        }
    } else if (SystemUiRouter::Instance().ShouldPassKeyToVanillaMenu(down, keynum, pszCurrentBinding)) {
        // Bug #1 fix: when CTextMenu takeover is OFF, pass valid slot keys straight through to vanilla ShowMenu!
        return g_exportfuncs.HUD_Key_Event ? g_exportfuncs.HUD_Key_Event(down, keynum, pszCurrentBinding) : 1;
    }
    if (WeaponSelector::Instance().HandleKeyEvent(down, keynum, pszCurrentBinding)) {
        return 0;
    }
    if (down) {
        auto& state = GetHudState();
        bool isSlotBind = false;
        if (pszCurrentBinding) {
            isSlotBind = (std::strncmp(pszCurrentBinding, "slot", 4) == 0) ||
                         (std::strcmp(pszCurrentBinding, "invnext") == 0) ||
                         (std::strcmp(pszCurrentBinding, "invprev") == 0);
        }
        bool isSlotKey = (keynum >= '0' && keynum <= '9') ||
                         keynum == K_MWHEELUP || keynum == K_MWHEELDOWN;
        if (isSlotBind || isSlotKey) {
            // Temporarily show vanilla CHudAmmo so the native top weapon selector remains usable
            state.weaponSelectUntil = state.elapsedTime + 2.8;
        } else if (keynum == K_MOUSE1 || keynum == K_ESCAPE) {
            state.weaponSelectUntil = 0.0;
        }
    }
    return g_exportfuncs.HUD_Key_Event ? g_exportfuncs.HUD_Key_Event(down, keynum, pszCurrentBinding) : 1;
}

int Hook_HUD_Redraw(float time, int intermission) {
    auto& state = GetHudState();
    state.intermission = (intermission != 0);
    ScoreboardTracker::Instance().SetIntermission(state.intermission);

    // Sven Co-op's vanilla scoreboard is VGUI1 (TeamFortressViewport::ShowScoreBoard), opened directly
    // inside client.dll::CHud::Redraw on `intermission` 0 -> 1 (and closed on 1 -> 0). Passing 0 while
    // sdiv_scoreboard is active cleanly suppresses it with zero hardcoded offsets and 0ms hot-toggle!
    const int passIntermission = IsScoreboardEnabled() ? 0 : intermission;

    int res = 1;
    {
        VanillaHudSuppressScope suppressVanilla;
        res = g_exportfuncs.HUD_Redraw ? g_exportfuncs.HUD_Redraw(time, passIntermission) : 1;
    }

    // Render Division 2 HUD here (AFTER 3D scene blit, BEFORE SCR_DrawNotify / VGUI2 / Chinese IME popup / Scoreboard!)
    UiHost::Instance().RenderInHudRedraw();
    return res;
}

int Hook_HUD_AddEntity(int type, cl_entity_t* ent, const char* modelname) {
    if (!WorldTracker::Instance().OnAddEntity(type, ent, modelname)) {
        return 0; // Hide vanilla HurtPopNumber sprite for SvenDivision players
    }
    return g_exportfuncs.HUD_AddEntity ? g_exportfuncs.HUD_AddEntity(type, ent, modelname) : 1;
}

void Hook_HUD_DrawTransparentTriangles() {
    if (g_exportfuncs.HUD_DrawTransparentTriangles) {
        g_exportfuncs.HUD_DrawTransparentTriangles();
    }
    WorldVfxRenderer::Instance().Render();
}

void Hook_IN_ActivateMouse() {
    if (ConfigMenu::Instance().IsOpen() || UiHost::Instance().IsTextMenuMouseActive() ||
        ScoreboardTracker::Instance().IsPointerMode()) {
        return; // Keep mouse unlocked while HUD Customizer GUI, Hold-Alt CTextMenu, or Scoreboard pointer is active
    }
    if (g_exportfuncs.IN_ActivateMouse) {
        g_exportfuncs.IN_ActivateMouse();
    }
}

void Hook_IN_Accumulate() {
    if (ConfigMenu::Instance().IsOpen() || UiHost::Instance().IsTextMenuMouseActive() ||
        ScoreboardTracker::Instance().IsPointerMode()) {
        return; // Prevent GoldSrc from warping cursor back to screen center
    }
    if (g_exportfuncs.IN_Accumulate) {
        g_exportfuncs.IN_Accumulate();
    }
}

void Hook_IN_MouseEvent(int mstate) {
    if (ConfigMenu::Instance().IsOpen()) {
        ConfigMenu::Instance().HandleMouseState(mstate);
        if (g_exportfuncs.IN_MouseEvent) {
            g_exportfuncs.IN_MouseEvent(0);
        }
        return;
    }
    if (ScoreboardTracker::Instance().IsPointerMode()) {
        UiHost::Instance().HandleScoreboardMouseState(mstate);
        if (g_exportfuncs.IN_MouseEvent) {
            g_exportfuncs.IN_MouseEvent(0);
        }
        return;
    }
    if (UiHost::Instance().IsTextMenuMouseActive()) {
        UiHost::Instance().HandleTextMenuMouseState(mstate);
        if (g_exportfuncs.IN_MouseEvent) {
            g_exportfuncs.IN_MouseEvent(0);
        }
        return;
    }
    if (g_exportfuncs.IN_MouseEvent) {
        g_exportfuncs.IN_MouseEvent(mstate);
    }
}

void Hook_CL_CreateMove(float frametime, usercmd_t* cmd, int active) {
    const bool menuOpen = ConfigMenu::Instance().IsOpen() || UiHost::Instance().IsTextMenuMouseActive() ||
                          ScoreboardTracker::Instance().IsPointerMode();
    float savedAngles[3] = {0.0f, 0.0f, 0.0f};
    if (menuOpen && g_engfuncs.GetViewAngles) {
        g_engfuncs.GetViewAngles(savedAngles);
    }
    if (g_exportfuncs.CL_CreateMove) {
        g_exportfuncs.CL_CreateMove(frametime, cmd, active);
    }
    // GoldSrc server SV_ShouldUpdatePing only transmits svc_pings (all players' ping & packet loss)
    // when IN_SCORE (1 << 15) is set in usercmd_t::buttons. Because we hook +showscores directly,
    // assert IN_SCORE while our scoreboard is visible so the server streams live pings for everyone!
    if (cmd && ScoreboardTracker::Instance().IsVisible()) {
        constexpr int kInScore = (1 << 15);
        cmd->buttons |= kInScore;
    }
    if (menuOpen && cmd) {
        constexpr int kInAttack = (1 << 0);
        constexpr int kInAttack2 = (1 << 11);
        GetHudState().attack2Held = false;
        cmd->buttons &= ~(kInAttack | kInAttack2);
        cmd->viewangles[0] = savedAngles[0];
        cmd->viewangles[1] = savedAngles[1];
        cmd->viewangles[2] = savedAngles[2];
        if (g_engfuncs.SetViewAngles) {
            g_engfuncs.SetViewAngles(savedAngles);
        }
    } else if (!menuOpen && cmd) {
        constexpr int kInAttack = (1 << 0);
        constexpr int kInJump = (1 << 1);
        constexpr int kInAttack2 = (1 << 11);
        // While switching weapons via WeaponSelector LMB-hold, strip IN_ATTACK strictly until
        // CurWeapon confirms the server switched away from the old weapon (prevents RTT misfire
        // while still allowing held LMB to fire immediately once the new weapon finishes Deploy).
        if (WeaponSelector::Instance().ShouldSuppressAttack()) {
            cmd->buttons &= ~kInAttack;
        }
        auto& state = GetHudState();
        state.attack2Held = (cmd->buttons & kInAttack2) != 0;
        // Only record combat fire on LMB (non-heal tools) or RMB strictly for true melee weapons.
        // RMB on guns is commonly ADS/Zoom/Scope/Silencer and must NOT fake-trigger kill detection!
        // (Ammo-consuming RMB alt-fires like SPAS-12 / M203 / Gauss already stamp lastFireTime via CurWeapon/AmmoX.)
        auto hasTokenCI = [](const std::string& hay, const char* needle) {
            const size_t nlen = std::strlen(needle);
            if (hay.size() < nlen) return false;
            for (size_t i = 0; i + nlen <= hay.size(); ++i) {
                bool ok = true;
                for (size_t j = 0; j < nlen; ++j) {
                    if (std::tolower(static_cast<unsigned char>(hay[i + j])) !=
                        std::tolower(static_cast<unsigned char>(needle[j]))) {
                        ok = false;
                        break;
                    }
                }
                if (ok) return true;
            }
            return false;
        };
        const bool isHealTool = hasTokenCI(state.weaponName, "medkit") ||
                                hasTokenCI(state.rawWeaponSpriteName, "medkit") ||
                                hasTokenCI(state.weaponName, "heal");
        const bool isPureMelee = state.hasActiveWeapon && state.clip < 0 && state.ammoType < 0 && !isHealTool;
        if (!isHealTool &&
            ((cmd->buttons & kInAttack) != 0 || (isPureMelee && (cmd->buttons & kInAttack2) != 0))) {
            state.lastFireTime = state.elapsedTime;
        }
        // Optional hand-saver AutoJump (default OFF): strictly clears IN_JUMP while airborne on land
        // so holding spacebar triggers a fresh jump on landing; always passes through in water/ladders/noclip/chat.
        if (IsAutoJumpEnabled() &&
            (cmd->buttons & kInJump) != 0 &&
            !UiHost::Instance().IsChatInputOpen() &&
            state.inGame && !state.hideCombatHud && !state.paused && !state.intermission &&
            !state.onGround && state.waterLevel < 2 &&
            state.moveType != 5 && state.moveType != 8) {
            cmd->buttons &= ~kInJump;
        }
    }
}

void Hook_HUD_ChatInputPosition(int* x, int* y) {
    if (g_exportfuncs.HUD_ChatInputPosition) {
        g_exportfuncs.HUD_ChatInputPosition(x, y);
    }
    UiHost::Instance().OnChatInputPositionQueried(x, y);
}

int Hook_HUD_GetStudioModelInterface(int version, r_studio_interface_t** ppinterface, engine_studio_api_t* pstudio) {
    if (pstudio) {
        ScoreboardTracker::Instance().SetEngineStudioApi(pstudio);
        WorldTracker::Instance().SetEngineStudioApi(pstudio);
    }
    return g_exportfuncs.HUD_GetStudioModelInterface
               ? g_exportfuncs.HUD_GetStudioModelInterface(version, ppinterface, pstudio)
               : 0;
}

void Hook_HUD_Shutdown() {
    ConfigMenu::Instance().Close();
    ScoreboardTracker::Instance().Shutdown();
    ShutdownVanillaHudSuppressor();
    WorldVfxRenderer::Instance().Shutdown();
    UiHost::Instance().Shutdown();
    if (g_exportfuncs.HUD_Shutdown) {
        g_exportfuncs.HUD_Shutdown();
    }
}

} // namespace

void InstallClientExportHooks(cl_exportfuncs_t* pExportFunc) {
    if (!pExportFunc) return;
    pExportFunc->HUD_Init = Hook_HUD_Init;
    pExportFunc->HUD_VidInit = Hook_HUD_VidInit;
    pExportFunc->HUD_Frame = Hook_HUD_Frame;
    pExportFunc->V_CalcRefdef = Hook_V_CalcRefdef;
    pExportFunc->HUD_PostRunCmd = Hook_HUD_PostRunCmd;
    pExportFunc->HUD_TxferPredictionData = Hook_HUD_TxferPredictionData;
    pExportFunc->HUD_Key_Event = Hook_HUD_Key_Event;
    pExportFunc->IN_ActivateMouse = Hook_IN_ActivateMouse;
    pExportFunc->IN_Accumulate = Hook_IN_Accumulate;
    pExportFunc->IN_MouseEvent = Hook_IN_MouseEvent;
    pExportFunc->CL_CreateMove = Hook_CL_CreateMove;
    pExportFunc->HUD_AddEntity = Hook_HUD_AddEntity;
    pExportFunc->HUD_DrawTransparentTriangles = Hook_HUD_DrawTransparentTriangles;
    pExportFunc->HUD_Redraw = Hook_HUD_Redraw;
    pExportFunc->HUD_ChatInputPosition = Hook_HUD_ChatInputPosition;
    pExportFunc->HUD_GetStudioModelInterface = Hook_HUD_GetStudioModelInterface;
    pExportFunc->HUD_Shutdown = Hook_HUD_Shutdown;
}

} // namespace sdiv
