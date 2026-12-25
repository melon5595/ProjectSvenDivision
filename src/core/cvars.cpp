#include "core/cvars.h"
#include "core/i18n.h"
#include "adapters/server_bridge.h"
#include "adapters/system_ui_router.h"
#include "core/plugin.h"
#include "data/scoreboard_tracker.h"
#include "data/textmsg_hook.h"
#include "data/usermsg_hook.h"
#include "data/world_tracker.h"
#include "render/config_menu.h"
#include "render/ui_host.h"

#include <cvardef.h>
#include <share.h>
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>

namespace sdiv {

namespace {

Cvars g_cvars{};
bool g_consoleReady = false;
FILE* g_logFile = nullptr;

void AppendLogLine(const char* prefix, const char* text) {
    if (!g_logFile) {
        return;
    }
    std::fprintf(g_logFile, "%s%s", prefix, text);
    std::fflush(g_logFile);
}

void CmdReloadUi() {
    Log("Reloading UI documents, stylesheets, and language pack...\n");
    UiHost::Instance().RequestReload();
}

void CmdVersion() {
    Log("ProjectSvenDivision v0.9.23 (The Division 2 Stylized Frosted Holographic HUD + Open Bridge)\n");
}

void CmdMenu() {
    ConfigMenu::Instance().Toggle();
}

void CmdToggle() {
    bool next = !IsPluginEnabled();
    SetCvarFloat("sdiv_enable", next ? 1.0f : 0.0f);
    Log("SvenDivision HUD hot-toggled: %s\n", next ? "ON (Division 2)" : "OFF (Vanilla SC)");
}

void CmdTestIsac() { TriggerSampleIsac(); }
void CmdTestWorld() { TriggerSampleWorldDmg(); }
void CmdTestNotify() { TriggerSampleNotify(); }
void CmdTestCenter() { TriggerSampleCenter(); }
void CmdTestMenu() { TriggerSampleTextMenu(); }
void CmdTestVote() { TriggerSampleVote(); }
void CmdTestChat() { TriggerSampleChat(); }
void CmdTestScoreboard() { TriggerSampleScoreboard(); }
void CmdTestPickup() { TriggerSamplePickup(); }
void CmdTestHev() { TriggerSampleHevHazard(); }
void CmdTestDamage() { TriggerSampleArmorBreak(); }
void CmdTestGrenade() { TriggerSampleGrenade(); }
void CmdTestVfx() { TriggerSampleWorldVfx(); }
void CmdTestWidget() { TriggerSampleWidget(); }
void CmdResetLayout() { ResetLayoutCvarsToDefault(); }

void CmdPresetName() {
    if (!g_engfuncs.Cmd_Argc || !g_engfuncs.Cmd_Argv) return;
    if (g_engfuncs.Cmd_Argc() < 3) {
        Log("Usage: sdiv_preset_name <1-4> <name>\n");
        return;
    }
    int slot = std::atoi(g_engfuncs.Cmd_Argv(1));
    std::string name;
    for (int i = 2; i < g_engfuncs.Cmd_Argc(); ++i) {
        if (!name.empty()) name.push_back(' ');
        const char* a = g_engfuncs.Cmd_Argv(i);
        if (a) name += a;
    }
    if (SetUserPresetName(slot, name)) {
        Log("Renamed preset slot #%d to '%s'.\n", slot, GetUserPresetName(slot).c_str());
    } else {
        Log("Invalid preset slot (use 1..4).\n");
    }
}

} // namespace

void TriggerSampleIsac() {
    RawHudTextMessage msg{};
    msg.channel = 5;
    msg.isNetMessage = true;
    msg.holdTime = 6.0f;
    msg.receivedAt = GetHudState().elapsedTime;
    msg.text = "ISAC // HOSTILES DETECTED\nProceed to extraction zone and neutralize Black Tusk squad";
    DispatchHudTextMessage(msg);
    Log("Dispatched sample ISAC ch5 game_text banner.\n");
}

void TriggerSampleWorldDmg() {
    const auto& s = GetHudState();
    float basePos[3] = {
        s.viewOrg[0] + s.viewForward[0] * 160.0f,
        s.viewOrg[1] + s.viewForward[1] * 160.0f,
        s.viewOrg[2] + s.viewForward[2] * 160.0f + 8.0f
    };
    WorldTracker::Instance().AddWorldDamagePop(basePos, 48, 0, s.elapsedTime);
    WorldTracker::Instance().AddWorldDamagePop(basePos, 185, 1, s.elapsedTime);
    WorldTracker::Instance().AddWorldDamagePop(basePos, 420, 2, s.elapsedTime);
    Log("Spawned sample 3D floating damage numbers ahead of view.\n");
}

void TriggerSampleNotify() {
    double now = GetHudState().elapsedTime;
    auto& sys = SystemUiRouter::Instance();
    if (IsChineseLang()) {
        sys.AddNotify("[SHD] \xE5\xB7\xB2\xE8\xBF\x9E\xE6\x8E\xA5\xE8\x87\xB3 SHD \xE6\x88\x98\xE6\x9C\xAF\xE7\xBD\x91\xE7\xBB\x9C", now);
        sys.AddNotify("[\xE8\xA1\xA5\xE7\xBB\x99] \xE6\x8B\xBE\xE5\x8F\x96\xE5\xBC\xB9\xE8\x8D\xAF\xE7\xAE\xB1 +120 \xE5\x8F\x91", now);
    } else {
        sys.AddNotify("[SHD] Connected to Tactical Network", now);
        sys.AddNotify("[SUPPLY] Picked up Ammo Crate +120 rounds", now);
    }
    Log("Dispatched sample HUD_PRINTNOTIFY stream.\n");
}

void TriggerSampleCenter() {
    double now = GetHudState().elapsedTime;
    SystemUiRouter::Instance().SetCenterPrint(
        IsChineseLang()
            ? "\xE8\xAD\xA6\xE5\x91\x8A // \xE6\xA3\x80\xE6\xB5\x8B\xE5\x88\xB0\xE9\xAB\x98\xE5\xA8\x81\xE8\x83\x81\xE5\x8F\x9B\xE5\x8F\x98\xE7\x89\xB9\xE5\xB7\xA5\xE6\x8E\xA5\xE8\xBF\x91\n\xE8\xAF\xB7\xE5\x9C\xA8 15 \xE7\xA7\x92\xE5\x86\x85\xE6\x92\xA4\xE7\xA6\xBB\xE8\x87\xB3\xE5\xAE\x89\xE5\x85\xA8\xE5\x8C\xBA"
            : "WARNING // ROGUE AGENT DETECTED NEARBY\nExtract to safe zone within 15 seconds",
        now, 4.5f);
    Log("Dispatched sample HUD_PRINTCENTER alert.\n");
}

void TriggerSampleTextMenu() {
    double now = GetHudState().elapsedTime;
    const char* sampleMenu = IsChineseLang()
        ? "\\ySHD // \xE6\x88\x98\xE6\x9C\xAF\xE8\xA1\xA5\xE7\xBB\x99\xE7\xAB\x99 (1/2)\n\n"
          "\\w1. \xE8\xB4\xAD\xE4\xB9\xB0\xE4\xB8\xBB\xE6\xAD\xA6\xE5\x99\xA8\xE9\x85\x8D\xE4\xBB\xB6\\R\\y$1,200\n"
          "\\w2. \xE8\xA1\xA5\xE5\x85\x85\xE6\x8A\xA4\xE7\x94\xB2\xE6\x9D\xBF (+100 AP)\\R\\y$450\n"
          "\\w3. \xE9\x9A\x8F\xE6\x9C\xBA\xE5\xA6\x82\xE5\xB0\xBC\xE7\xAC\xA6\xE6\x96\x87\\R\\y$800\n"
          "\\d4. \xE5\xB7\xB2\xE9\x94\x81\xE5\xAE\x9A\xE7\x9A\x84\xE9\xA1\xB9\xE7\x9B\xAE (\xE9\x9C\x80\xE8\xA6\x81 Lv.50)\n\n"
          "\\w9. \xE4\xB8\x8B\xE4\xB8\x80\xE9\xA1\xB5\n"
          "\\r0. \xE9\x80\x80\xE5\x87\xBA\xE8\x8F\x9C\xE5\x8D\x95\n"
        : "\\ySHD // TACTICAL SUPPLY STATION (1/2)\n\n"
          "\\w1. Buy Primary Weapon Mod\\R\\y$1,200\n"
          "\\w2. Refill Armor Plates (+100 AP)\\R\\y$450\n"
          "\\w3. Random Tactical Perk\\R\\y$800\n"
          "\\d4. Locked Item (Requires Lv.50)\n\n"
          "\\w9. Next Page\n"
          "\\r0. Exit Menu\n";
    // Valid slots: 1, 2, 3, 9, 0 (bit0, bit1, bit2, bit8, bit9)
    int validSlots = (1 << 0) | (1 << 1) | (1 << 2) | (1 << 8) | (1 << 9);
    SystemUiRouter::Instance().HandleShowMenu(validSlots, 12, 0x80, sampleMenu, now);
    Log("Dispatched sample Division 2 CTextMenu overlay.\n");
}

void TriggerSampleVote() {
    SystemUiRouter::Instance().HandleVoteMenu(
        1, "Change map to stadium4?", "Yes", "No", GetHudState().elapsedTime);
    Log("Dispatched sample Division 2 Vote Card overlay.\n");
}

void TriggerSampleChat() {
    const double now = GetHudState().elapsedTime;
    auto& sr = SystemUiRouter::Instance();
    if (IsChineseLang()) {
        sr.AddChatPlayer(1, "Linyy97", "\xE5\x89\x8D\xE9\x9D\xA2\xE8\xB5\xB0\xE5\xBB\x8A\xE6\x9C\x89\xE9\x87\x8D\xE8\xA3\x85\xE7\x82\xAE\xE5\x8F\xB0\xEF\xBC\x8C\xE5\x85\x88\xE6\xB8\x85\xE5\xB7\xA6\xE4\xBE\xA7\xE6\x8E\xA9\xE4\xBD\x93", false, false, false, now);
        sr.AddChatPlayer(2, "FreeWorld", "\xE6\x94\xB6\xE5\x88\xB0\xEF\xBC\x8C\xE6\x88\x91\xE5\xB8\xA6\xE5\x8C\xBB\xE7\x96\x97\xE5\x8C\x85\xE8\xB7\x9F\xE4\xB8\x8A\xE4\xBA\x86", true, false, false, now);
        sr.AddChatSystem("[Ecco] \xE5\xB7\xB2\xE8\xB4\xAD\xE4\xB9\xB0\xE3\x80\x8C\xE6\x88\x98\xE6\x9C\xAF\xE6\x8A\xA4\xE7\x9B\xBE\xE3\x80\x8D(-150 \xE4\xBF\xA1\xE7\x94\xA8\xE7\x82\xB9)", now);
        sr.AddChatSystem("[\xE7\xAE\xA1\xE7\x90\x86] \xE5\x85\xA8\xE5\xA2\x83\xE5\xB0\x81\xE9\x94\x81 2 \xE5\x8F\x8C\xE6\x80\x81\xE8\x81\x8A\xE5\xA4\xA9\xE6\xA1\x86\xE5\xB7\xB2\xE5\xB0\xB1\xE7\xBB\xAA\xEF\xBC\x8C\xE6\x8C\x89 Y/U \xE5\xB1\x95\xE5\xBC\x80", now);
    } else {
        sr.AddChatPlayer(1, "Linyy97", "Heavy turret down the hallway, clear left cover first.", false, false, false, now);
        sr.AddChatPlayer(2, "FreeWorld", "Copy that, moving up with medkit ready.", true, false, false, now);
        sr.AddChatSystem("[Ecco] Purchased Tactical Shield (-150 Credits)", now);
        sr.AddChatSystem("[SHD] Division 2 dual-state chatbox ready. Press Y / U to chat.", now);
    }
    Log("Dispatched sample Division 2 Chatbox preview messages.\n");
}

void TriggerSampleScoreboard() {
    ScoreboardTracker::Instance().TogglePreview(GetHudState().elapsedTime);
    Log("Toggled Division 2 Scoreboard preview.\n");
}

void TriggerSamplePickup() {
    auto& state = GetHudState();
    state.AddOrMergePickup("wpn:9mmAR", PickupKind::Weapon, "MP5 / 9MMAR", "../icons/icon_weapon.tga", 1, "weapon_9mmAR");
    state.AddOrMergePickup("ammo:9mm", PickupKind::Ammo, "9MM", "../icons/icon_ammo.tga", 30);
    state.AddOrMergePickup("item:battery", PickupKind::Armor, TrStr("pickup.battery", "HEV \xE6\x8A\xA4\xE7\x94\xB2\xE7\x94\xB5\xE6\xB1\xA0"), "../icons/icon_armor.tga", 15);
    state.AddOrMergePickup("item:medkit", PickupKind::Medkit, TrStr("pickup.medkit", "\xE6\x80\xA5\xE6\x95\x91\xE5\x8C\x85"), "../icons/icon_medkit.tga", 25);
    Log("Dispatched sample bottom-left Division 2 Pickup Feed items.\n");
}

void TriggerSampleHevHazard() {
    auto& state = GetHudState();
    const double exp = state.elapsedTime + 6.5;
    state.hevHazardExpireAt[0] = exp; // Burn
    state.hevHazardExpireAt[2] = exp; // Shock
    state.hevHazardExpireAt[6] = exp; // Radiation
    Log("Dispatched sample HEV hazard warning icons (Fire / Shock / Rad).\n");
}

void TriggerSampleArmorBreak() {
    auto& state = GetHudState();
    const double now = state.elapsedTime;
    state.lastDamageTime = static_cast<float>(now);
    state.lastArmorHitAt = now;
    state.lastArmorBreakAt = now;
    state.lastHealthHitAt = now;
    state.lastHitIntensity = 0.92f;
    state.trailingArmor = static_cast<float>((std::max)(state.armor + 35, 65));
    state.trailingHealth = static_cast<float>((std::max)(state.health + 22, 60));
    Log("Dispatched sample Division 2 armor shatter + impact recoil preview.\n");
}

void TriggerSampleGrenade() {
    WorldTracker::Instance().AddSampleGrenade(GetHudState().elapsedTime);
    Log("Spawned sample Division 2 grenade hazard warning (front + rear direction).\n");
}

void TriggerSampleWorldVfx() {
    WorldTracker::Instance().AddSampleWorldVfx(GetHudState().elapsedTime);
    Log("Spawned sample 3D Division 2 downed revive ring + 5 color-coded loot pillars ahead.\n");
}

void TriggerSampleWidget() {
    const double now = GetHudState().elapsedTime;
    auto& br = ServerBridge::Instance();
    const bool zh = IsChineseLang();
    br.HandleServerPacket(
        zh ? "WDEF|demo_widget|frosted|1.8|43.0|272|#4CE0FF|\xE7\xA7\xAF\xE6\x9C\xA8\xE9\x9D\xA2\xE6\x9D\xBF\xE7\xA4\xBA\xE4\xBE\x8B"
           : "WDEF|demo_widget|frosted|1.8|43.0|272|#4CE0FF|Custom Server Widget",
        now, false);
    br.HandleServerPacket(
        zh ? "WBLK|demo_widget|hdr|title|\xE6\x88\x98\xE6\x9C\xAF\xE6\x8A\x80\xE8\x83\xBD\xE7\x9B\x91\xE6\x8E\xA7|#4CE0FF|badge"
           : "WBLK|demo_widget|hdr|title|TACTICAL SKILL MONITOR|#4CE0FF|badge",
        now, false);
    br.HandleServerPacket(
        zh ? "WBLK|demo_widget|bar|energy|\xE8\x83\xBD\xE9\x87\x8F\xE5\x85\x85\xE8\x83\xBD|#4CE0FF|thick"
           : "WBLK|demo_widget|bar|energy|SHD ENERGY|#4CE0FF|thick",
        now, false);
    br.HandleServerPacket(
        zh ? "WBLK|demo_widget|timer|cd|\xE5\x9C\xA3\xE5\x85\x89\xE5\x86\xB7\xE5\x8D\xB4|#FF8C1E|opt=show_cd"
           : "WBLK|demo_widget|timer|cd|SKILL COOLDOWN|#FF8C1E|opt=show_cd",
        now, false);
    br.HandleServerPacket("WBLK|demo_widget|sep|||", now, false);
    br.HandleServerPacket(
        zh ? "WBLK|demo_widget|kv|wave|\xE5\xBD\x93\xE5\x89\x8D\xE6\xB3\xA2\xE6\xAC\xA1|#FFB24A|"
           : "WBLK|demo_widget|kv|wave|CURRENT WAVE|#FFB24A|",
        now, false);
    br.HandleServerPacket(
        zh ? "WBLK|demo_widget|pills|tags||#5CE89A|opt=show_tags"
           : "WBLK|demo_widget|pills|tags||#5CE89A|opt=show_tags",
        now, false);
    br.HandleServerPacket(
        zh ? "WOPT|demo_widget|show_cd|bool|1|\xE6\x98\xBE\xE7\xA4\xBA\xE6\x8A\x80\xE8\x83\xBD\xE5\x86\xB7\xE5\x8D\xB4\xE6\x9D\xA1"
           : "WOPT|demo_widget|show_cd|bool|1|Show Cooldown Bar",
        now, false);
    br.HandleServerPacket(
        zh ? "WOPT|demo_widget|show_tags|bool|1|\xE6\x98\xBE\xE7\xA4\xBA\xE5\xA2\x9E\xE7\x9B\x8A\xE7\x8A\xB6\xE6\x80\x81\xE8\x83\xB6\xE5\x9B\x8A"
           : "WOPT|demo_widget|show_tags|bool|1|Show Status Pills",
        now, false);
    br.HandleServerPacket(
        zh ? "WSET|demo_widget|12.0|badge=LV.5|energy=78/100|cd=8.5/12.0|wave=WAVE 4 / 10|tags=\xE6\xB2\xBB\xE7\x96\x97+30%:green;\xE6\x8A\xA4\xE7\x9B\xBE:cyan;\xE8\xB6\x85\xE8\xBD\xBD:orange"
           : "WSET|demo_widget|12.0|badge=LV.5|energy=78/100|cd=8.5/12.0|wave=WAVE 4 / 10|tags=HEAL+30%:green;SHIELD:cyan;OVERDRIVE:orange",
        now, false);
    Log("Dispatched sample Open Bridge v2 building-block widget (demo_widget).\n");
}

void DispatchNativePreviewSamples() {
    TriggerSampleIsac();
    TriggerSampleNotify();
    TriggerSampleCenter();
    TriggerSampleTextMenu();
    TriggerSampleVote();
    TriggerSampleChat();
    TriggerSamplePickup();
    TriggerSampleHevHazard();
    SystemUiRouter::Instance().SetTargetInfo(
        IsChineseLang()
            ? "\xE7\x8E\xA9\xE5\xAE\xB6: Agent_Kestrel\n\xE8\xA1\x80\xE9\x87\x8F: 100\n\xE6\x8A\xA4\xE7\x94\xB2: 85"
            : "Player: Agent_Kestrel\nHealth: 100\nArmor: 85",
        80, 230, 140, 3.5f, GetHudState().elapsedTime);
}

void DispatchBridgePreviewSamples() {
    TriggerSampleWorldDmg();
}

void DispatchAllPreviewSamples() {
    DispatchNativePreviewSamples();
    DispatchBridgePreviewSamples();
}

void SetCvarFloat(const char* name, float val) {
    if (!name || !g_engfuncs.Cvar_SetValue) return;
    g_engfuncs.Cvar_SetValue(name, val);
}

void SetCvarString(const char* name, const char* val) {
    if (!name || !val || !g_engfuncs.Cvar_Set) return;
    g_engfuncs.Cvar_Set(name, val);
}

void ResetLayoutCvarsToDefault() {
    SetCvarFloat("sdiv_hud_1p_x", 29.0f);
    SetCvarFloat("sdiv_hud_1p_y", 70.0f);
    SetCvarFloat("sdiv_hud_3p_x", 51.0f);
    SetCvarFloat("sdiv_hud_3p_y", 65.0f);
    SetCvarFloat("sdiv_minimap_x", 1.8f);
    SetCvarFloat("sdiv_minimap_y", 2.2f);
    SetCvarFloat("sdiv_rail_x", -1.0f);
    SetCvarFloat("sdiv_rail_y", 2.2f);
    SetCvarFloat("sdiv_chat_x", 1.8f);
    SetCvarFloat("sdiv_chat_y", 87.5f);
    SetCvarFloat("sdiv_chat_width", 430.0f);
    SetCvarFloat("sdiv_chat_font", 16.0f);
    SetCvarFloat("sdiv_chat_lines", 6.0f);
    SetCvarFloat("sdiv_chat_scale", 1.10f);
    SetCvarFloat("sdiv_pickup_x", 97.2f);
    SetCvarFloat("sdiv_pickup_y", 96.8f);
    SetCvarFloat("sdiv_pickup_scale", 0.92f);
    SetCvarFloat("sdiv_squad_x", 97.2f);
    SetCvarFloat("sdiv_squad_y", 80.5f);
    SetCvarFloat("sdiv_wpn_x", 97.2f);
    SetCvarFloat("sdiv_wpn_y", 43.0f);
    ServerBridge::Instance().ResetAllWidgetLayouts();
    Log("Applied zero-collision default layout (including all bridge widget anchors).\n");
}

void ResetAllCvarsToDefault() {
    SetCvarFloat("sdiv_enable", 1.0f);
    SetCvarFloat("sdiv_lang", 0.0f);
    SetCvarFloat("sdiv_vitals", 1.0f);
    SetCvarFloat("sdiv_hide_vanilla", 1.0f);
    SetCvarFloat("sdiv_crosshair_ammo", 1.0f);
    SetCvarFloat("sdiv_damage_arc", 1.0f);
    SetCvarFloat("sdiv_crosshair", 0.0f);
    SetCvarFloat("sdiv_xhair_style", 0.0f);
    SetCvarFloat("sdiv_xhair_color", 0.0f);
    SetCvarFloat("sdiv_xhair_size", 7.0f);
    SetCvarFloat("sdiv_xhair_thick", 1.6f);
    SetCvarFloat("sdiv_xhair_gap", 5.0f);
    SetCvarFloat("sdiv_xhair_dot", 1.0f);
    SetCvarFloat("sdiv_xhair_outline", 1.0f);
    SetCvarFloat("sdiv_xhair_dynamic", 1.0f);
    SetCvarFloat("sdiv_xhair_alpha", 0.95f);
    SetCvarFloat("sdiv_arc_pos", 0.0f);
    SetCvarFloat("sdiv_arc_color", 1.0f);
    SetCvarFloat("sdiv_arc_radius", 25.0f);
    SetCvarFloat("sdiv_arc_thick", 2.0f);
    SetCvarFloat("sdiv_arc_alpha", 0.95f);
    SetCvarFloat("sdiv_hitmarker", 1.0f);
    SetCvarFloat("sdiv_hitmarker_style", 0.0f);
    SetCvarFloat("sdiv_wpn_selector", 1.0f);
    SetCvarFloat("sdiv_wpn_cols", 4.0f);
    SetCvarFloat("sdiv_wpn_card", 1.0f);
    SetCvarFloat("sdiv_wpnsel_x", 50.0f);
    SetCvarFloat("sdiv_wpnsel_y", 4.5f);
    SetCvarFloat("sdiv_wpnsel_scale", 1.0f);
    SetCvarFloat("sdiv_pickup", 1.0f);
    SetCvarFloat("sdiv_pickup_x", 97.2f);
    SetCvarFloat("sdiv_pickup_y", 96.8f);
    SetCvarFloat("sdiv_pickup_scale", 0.92f);
    SetCvarFloat("sdiv_hev_status", 1.0f);
    SetCvarFloat("sdiv_isac", 1.0f);
    SetCvarFloat("sdiv_isac_x", 50.0f);
    SetCvarFloat("sdiv_isac_y", 2.4f);
    SetCvarFloat("sdiv_isac_scale", 1.0f);
    SetCvarFloat("sdiv_bridge", 1.0f);
    SetCvarFloat("sdiv_legacy_map_isac", 1.0f);
    SetCvarString("sdiv_slots", "hp,ap,fl,spd");
    SetCvarFloat("sdiv_blur", 1.0f);
    SetCvarFloat("sdiv_glass_alpha", 0.60f);
    SetCvarFloat("sdiv_squad_2d", 1.0f);
    SetCvarFloat("sdiv_squad_3d", 1.0f);
    SetCvarFloat("sdiv_squad_max", 4.0f);
    SetCvarFloat("sdiv_tm3d_wall", 1.0f);
    SetCvarFloat("sdiv_tm3d_dist_mode", 0.0f);
    SetCvarFloat("sdiv_tm3d_bars", 1.0f);
    SetCvarFloat("sdiv_tm3d_diamond", 1.0f);
    SetCvarFloat("sdiv_tm3d_stack", 1.0f);
    SetCvarFloat("sdiv_tm3d_max", 8.0f);
    SetCvarFloat("sdiv_tm3d_range", 200.0f);
    SetCvarFloat("sdiv_tm3d_scale", 1.0f);
    SetCvarFloat("sdiv_tm3d_alpha", 0.95f);
    SetCvarFloat("sdiv_tm3d_height", 6.0f);
    SetCvarFloat("sdiv_ally_glow", 1.0f);
    SetCvarFloat("sdiv_ally_glow_mode", 0.0f);
    SetCvarFloat("sdiv_ally_glow_color", 0.0f);
    SetCvarFloat("sdiv_ally_glow_dist", 80.0f);
    SetCvarFloat("sdiv_ally_glow_thick", 12.0f);
    SetCvarFloat("sdiv_ally_glow_walldist", 1.0f);
    SetCvarFloat("sdiv_minimap", 1.0f);
    SetCvarFloat("sdiv_minimap_lidar", 1.0f);
    SetCvarFloat("sdiv_minimap_range", 1.0f);
    SetCvarFloat("sdiv_minimap_lidar_alpha", 0.90f);
    SetCvarFloat("sdiv_pvp_rogue", 1.0f);
    SetCvarFloat("sdiv_hide_spec", 1.0f);
    SetCvarFloat("sdiv_notify", 1.0f);
    SetCvarFloat("sdiv_notify_style", 0.0f);
    SetCvarFloat("sdiv_center", 1.0f);
    SetCvarFloat("sdiv_center_style", 1.0f);
    SetCvarFloat("sdiv_textmenu", 1.0f);
    SetCvarFloat("sdiv_menu_style", 1.0f);
    SetCvarFloat("sdiv_vote", 1.0f);
    SetCvarFloat("sdiv_vote_x", 2.4f);
    SetCvarFloat("sdiv_vote_y", 19.5f);
    SetCvarFloat("sdiv_vote_scale", 1.0f);
    SetCvarFloat("sdiv_chat", 1.0f);
    SetCvarFloat("sdiv_chat_idle_style", 0.0f);
    SetCvarFloat("sdiv_chat_time", 1.0f);
    SetCvarFloat("sdiv_chat_chan", 1.0f);
    SetCvarFloat("sdiv_chat_diamond", 1.0f);
    SetCvarFloat("sdiv_chat_lines", 6.0f);
    SetCvarFloat("sdiv_chat_fade", 12.0f);
    SetCvarFloat("sdiv_chat_width", 430.0f);
    SetCvarFloat("sdiv_chat_font", 16.0f);
    SetCvarFloat("sdiv_chat_alpha", 0.62f);
    SetCvarFloat("sdiv_chat_scale", 1.10f);
    SetCvarFloat("sdiv_chat_x", 1.8f);
    SetCvarFloat("sdiv_chat_y", 87.5f);
    SetCvarFloat("sdiv_scoreboard", 1.0f);
    SetCvarFloat("sdiv_sb_avatar", 1.0f);
    SetCvarFloat("sdiv_sb_vitals", 1.0f);
    SetCvarFloat("sdiv_sb_loss", 1.0f);
    SetCvarFloat("sdiv_sb_steamid", 1.0f);
    SetCvarFloat("sdiv_sb_scale", 1.0f);
    SetCvarFloat("sdiv_target_info", 1.0f);
    SetCvarFloat("sdiv_target_pos", 0.0f);
    SetCvarFloat("sdiv_target_style", 0.0f);
    SetCvarFloat("sdiv_ecco_credits", 1.0f);
    SetCvarFloat("sdiv_world_mob_hp", 1.0f);
    SetCvarFloat("sdiv_world_mob_name", 1.0f);
    SetCvarFloat("sdiv_world_mob_height", 10.0f);
    SetCvarFloat("sdiv_grenade_warn", 1.0f);
    SetCvarFloat("sdiv_grenade_range", 10.0f);
    SetCvarFloat("sdiv_spd_color", 1.0f);
    SetCvarFloat("sdiv_autojump", 0.0f);
    SetCvarFloat("sdiv_spec_hud", 1.0f);
    SetCvarFloat("sdiv_vignette", 1.0f);
    SetCvarFloat("sdiv_vignette_alpha", 0.55f);
    SetCvarFloat("sdiv_revive_ring", 1.0f);
    SetCvarFloat("sdiv_loot_beams", 1.0f);
    SetCvarFloat("sdiv_loot_ammo", 1.0f);
    SetCvarFloat("sdiv_loot_badge", 1.0f);
    SetCvarFloat("sdiv_loot_width", 1.15f);
    SetCvarFloat("sdiv_loot_range", 22.0f);
    SetCvarFloat("sdiv_loot_alpha", 0.85f);
    SetCvarFloat("sdiv_world_dmg_num", 1.0f);
    SetCvarFloat("sdiv_dmg_scale", 0.82f);
    SetCvarFloat("sdiv_dmg_motion", 0.0f);
    SetCvarFloat("sdiv_dmg_crit_scale", 1.25f);
    SetCvarFloat("sdiv_overlay_scale", 1.0f);
    SetCvarFloat("sdiv_tilt_strength", 1.0f);
    SetCvarFloat("sdiv_sway_strength", 1.0f);
    SetCvarFloat("sdiv_glitch_strength", 1.0f);
    SetCvarFloat("sdiv_hud_1p_x", 29.0f);
    SetCvarFloat("sdiv_hud_1p_y", 70.0f);
    SetCvarFloat("sdiv_hud_3p_x", 51.0f);
    SetCvarFloat("sdiv_hud_3p_y", 65.0f);
    SetCvarFloat("sdiv_minimap_x", 1.8f);
    SetCvarFloat("sdiv_minimap_y", 2.2f);
    SetCvarFloat("sdiv_rail_x", -1.0f);
    SetCvarFloat("sdiv_rail_y", 2.2f);
    SetCvarFloat("sdiv_hud_scale", 1.0f);
    SetCvarFloat("sdiv_minimap_x", 1.8f);
    SetCvarFloat("sdiv_minimap_y", 2.2f);
    SetCvarFloat("sdiv_minimap_scale", 1.0f);
    SetCvarFloat("sdiv_rail_x", -1.0f);
    SetCvarFloat("sdiv_rail_y", 2.2f);
    SetCvarFloat("sdiv_rail_scale", 1.0f);
    SetCvarFloat("sdiv_squad_x", 97.2f);
    SetCvarFloat("sdiv_squad_y", 80.5f);
    SetCvarFloat("sdiv_squad_scale", 1.0f);
    SetCvarFloat("sdiv_wpn_x", 97.2f);
    SetCvarFloat("sdiv_wpn_y", 43.0f);
    SetCvarFloat("sdiv_wpn_scale", 1.0f);
    SetCvarFloat("sdiv_notify_x", 2.0f);
    SetCvarFloat("sdiv_notify_y", 2.4f);
    SetCvarFloat("sdiv_center_x", 50.0f);
    SetCvarFloat("sdiv_center_y", 30.0f);
    SetCvarFloat("sdiv_center_scale", 1.0f);
    SetCvarFloat("sdiv_menu_x", 2.4f);
    SetCvarFloat("sdiv_menu_y", 28.0f);
    SetCvarFloat("sdiv_menu_scale", 1.0f);
    SetCvarFloat("sdiv_target_x", 50.0f);
    SetCvarFloat("sdiv_target_y", 82.0f);
    ServerBridge::Instance().ResetAllWidgetPrefs();
    Log("Reset all SvenDivision settings and bridge widget preferences to factory defaults.\n");
}

Cvars& GetCvars() {
    return g_cvars;
}

void SetConsoleReady(bool ready) {
    g_consoleReady = ready;
}

void ResetLogFile() {
    CloseLogFile();
    std::filesystem::path logPath = std::filesystem::path(GetAssetRootDir()) / "svendivision.log";
    std::error_code ec;
    std::filesystem::create_directories(logPath.parent_path(), ec);
    g_logFile = _fsopen(logPath.string().c_str(), "wb", _SH_DENYNO);
    if (g_logFile) {
        std::fprintf(g_logFile, "=== ProjectSvenDivision startup log ===\n");
        std::fflush(g_logFile);
    }
}

void CloseLogFile() {
    if (g_logFile) {
        std::fclose(g_logFile);
        g_logFile = nullptr;
    }
}

void RegisterCvarsAndCommands() {
    if (!g_engfuncs.pfnRegisterVariable || !g_engfuncs.pfnAddCommand) {
        return;
    }
    g_cvars.enable = g_engfuncs.pfnRegisterVariable("sdiv_enable", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.lang = g_engfuncs.pfnRegisterVariable("sdiv_lang", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.vitals = g_engfuncs.pfnRegisterVariable("sdiv_vitals", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.hideVanilla = g_engfuncs.pfnRegisterVariable("sdiv_hide_vanilla", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.crosshairAmmo = g_engfuncs.pfnRegisterVariable("sdiv_crosshair_ammo", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.damageArc = g_engfuncs.pfnRegisterVariable("sdiv_damage_arc", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.divisionCrosshair = g_engfuncs.pfnRegisterVariable("sdiv_crosshair", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.xhairStyle = g_engfuncs.pfnRegisterVariable("sdiv_xhair_style", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.xhairColor = g_engfuncs.pfnRegisterVariable("sdiv_xhair_color", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.xhairSize = g_engfuncs.pfnRegisterVariable("sdiv_xhair_size", "7.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.xhairThick = g_engfuncs.pfnRegisterVariable("sdiv_xhair_thick", "1.6", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.xhairGap = g_engfuncs.pfnRegisterVariable("sdiv_xhair_gap", "5.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.xhairDot = g_engfuncs.pfnRegisterVariable("sdiv_xhair_dot", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.xhairOutline = g_engfuncs.pfnRegisterVariable("sdiv_xhair_outline", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.xhairDynamic = g_engfuncs.pfnRegisterVariable("sdiv_xhair_dynamic", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.xhairAlpha = g_engfuncs.pfnRegisterVariable("sdiv_xhair_alpha", "0.95", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.arcPos = g_engfuncs.pfnRegisterVariable("sdiv_arc_pos", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.arcColor = g_engfuncs.pfnRegisterVariable("sdiv_arc_color", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.arcRadius = g_engfuncs.pfnRegisterVariable("sdiv_arc_radius", "25.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.arcThick = g_engfuncs.pfnRegisterVariable("sdiv_arc_thick", "2.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.arcAlpha = g_engfuncs.pfnRegisterVariable("sdiv_arc_alpha", "0.95", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.hitmarker = g_engfuncs.pfnRegisterVariable("sdiv_hitmarker", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.hitmarkerStyle = g_engfuncs.pfnRegisterVariable("sdiv_hitmarker_style", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.wpnSelector = g_engfuncs.pfnRegisterVariable("sdiv_wpn_selector", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.wpnCols = g_engfuncs.pfnRegisterVariable("sdiv_wpn_cols", "4", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.wpnCard = g_engfuncs.pfnRegisterVariable("sdiv_wpn_card", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.wpnSelX = g_engfuncs.pfnRegisterVariable("sdiv_wpnsel_x", "50.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.wpnSelY = g_engfuncs.pfnRegisterVariable("sdiv_wpnsel_y", "4.5", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.wpnSelScale = g_engfuncs.pfnRegisterVariable("sdiv_wpnsel_scale", "1.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.pickup = g_engfuncs.pfnRegisterVariable("sdiv_pickup", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.pickupX = g_engfuncs.pfnRegisterVariable("sdiv_pickup_x", "97.2", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.pickupY = g_engfuncs.pfnRegisterVariable("sdiv_pickup_y", "96.8", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.pickupScale = g_engfuncs.pfnRegisterVariable("sdiv_pickup_scale", "0.92", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.hevStatus = g_engfuncs.pfnRegisterVariable("sdiv_hev_status", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.isac = g_engfuncs.pfnRegisterVariable("sdiv_isac", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.isacX = g_engfuncs.pfnRegisterVariable("sdiv_isac_x", "50.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.isacY = g_engfuncs.pfnRegisterVariable("sdiv_isac_y", "2.4", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.isacScale = g_engfuncs.pfnRegisterVariable("sdiv_isac_scale", "1.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.bridge = g_engfuncs.pfnRegisterVariable("sdiv_bridge", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.protoVer = g_engfuncs.pfnRegisterVariable("sdiv_proto_ver", "2", FCVAR_CLIENTDLL);
    g_cvars.legacyMapIsac = g_engfuncs.pfnRegisterVariable("sdiv_legacy_map_isac", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.slots = g_engfuncs.pfnRegisterVariable("sdiv_slots", "hp,ap,fl,spd", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.blur = g_engfuncs.pfnRegisterVariable("sdiv_blur", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.glassAlpha = g_engfuncs.pfnRegisterVariable("sdiv_glass_alpha", "0.60", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.squad2d = g_engfuncs.pfnRegisterVariable("sdiv_squad_2d", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.squad3d = g_engfuncs.pfnRegisterVariable("sdiv_squad_3d", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.squadMax = g_engfuncs.pfnRegisterVariable("sdiv_squad_max", "4", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.tm3dWall = g_engfuncs.pfnRegisterVariable("sdiv_tm3d_wall", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.tm3dDistMode = g_engfuncs.pfnRegisterVariable("sdiv_tm3d_dist_mode", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.tm3dBars = g_engfuncs.pfnRegisterVariable("sdiv_tm3d_bars", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.tm3dDiamond = g_engfuncs.pfnRegisterVariable("sdiv_tm3d_diamond", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.tm3dStack = g_engfuncs.pfnRegisterVariable("sdiv_tm3d_stack", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.tm3dMax = g_engfuncs.pfnRegisterVariable("sdiv_tm3d_max", "8", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.tm3dRange = g_engfuncs.pfnRegisterVariable("sdiv_tm3d_range", "200.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.tm3dScale = g_engfuncs.pfnRegisterVariable("sdiv_tm3d_scale", "1.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.tm3dAlpha = g_engfuncs.pfnRegisterVariable("sdiv_tm3d_alpha", "0.95", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.tm3dHeight = g_engfuncs.pfnRegisterVariable("sdiv_tm3d_height", "6.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.allyGlow = g_engfuncs.pfnRegisterVariable("sdiv_ally_glow", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.allyGlowMode = g_engfuncs.pfnRegisterVariable("sdiv_ally_glow_mode", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.allyGlowColor = g_engfuncs.pfnRegisterVariable("sdiv_ally_glow_color", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.allyGlowDist = g_engfuncs.pfnRegisterVariable("sdiv_ally_glow_dist", "80.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.allyGlowThick = g_engfuncs.pfnRegisterVariable("sdiv_ally_glow_thick", "12.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.allyGlowWallDist = g_engfuncs.pfnRegisterVariable("sdiv_ally_glow_walldist", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.minimap = g_engfuncs.pfnRegisterVariable("sdiv_minimap", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.minimapLidar = g_engfuncs.pfnRegisterVariable("sdiv_minimap_lidar", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.minimapRange = g_engfuncs.pfnRegisterVariable("sdiv_minimap_range", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.minimapLidarAlpha = g_engfuncs.pfnRegisterVariable("sdiv_minimap_lidar_alpha", "0.90", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.pvpRogue = g_engfuncs.pfnRegisterVariable("sdiv_pvp_rogue", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.hideSpec = g_engfuncs.pfnRegisterVariable("sdiv_hide_spec", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.notify = g_engfuncs.pfnRegisterVariable("sdiv_notify", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.notifyStyle = g_engfuncs.pfnRegisterVariable("sdiv_notify_style", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.centerPrint = g_engfuncs.pfnRegisterVariable("sdiv_center", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.centerStyle = g_engfuncs.pfnRegisterVariable("sdiv_center_style", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.textMenu = g_engfuncs.pfnRegisterVariable("sdiv_textmenu", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.menuStyle = g_engfuncs.pfnRegisterVariable("sdiv_menu_style", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.vote = g_engfuncs.pfnRegisterVariable("sdiv_vote", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.voteX = g_engfuncs.pfnRegisterVariable("sdiv_vote_x", "2.4", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.voteY = g_engfuncs.pfnRegisterVariable("sdiv_vote_y", "19.5", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.voteScale = g_engfuncs.pfnRegisterVariable("sdiv_vote_scale", "1.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.chat = g_engfuncs.pfnRegisterVariable("sdiv_chat", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.chatIdleStyle = g_engfuncs.pfnRegisterVariable("sdiv_chat_idle_style", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.chatTime = g_engfuncs.pfnRegisterVariable("sdiv_chat_time", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.chatChan = g_engfuncs.pfnRegisterVariable("sdiv_chat_chan", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.chatDiamond = g_engfuncs.pfnRegisterVariable("sdiv_chat_diamond", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.chatLines = g_engfuncs.pfnRegisterVariable("sdiv_chat_lines", "6", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.chatFade = g_engfuncs.pfnRegisterVariable("sdiv_chat_fade", "12.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.chatWidth = g_engfuncs.pfnRegisterVariable("sdiv_chat_width", "430.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.chatFont = g_engfuncs.pfnRegisterVariable("sdiv_chat_font", "16.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.chatAlpha = g_engfuncs.pfnRegisterVariable("sdiv_chat_alpha", "0.62", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.chatScale = g_engfuncs.pfnRegisterVariable("sdiv_chat_scale", "1.10", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.chatX = g_engfuncs.pfnRegisterVariable("sdiv_chat_x", "1.8", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.chatY = g_engfuncs.pfnRegisterVariable("sdiv_chat_y", "87.5", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.scoreboard = g_engfuncs.pfnRegisterVariable("sdiv_scoreboard", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.sbAvatar = g_engfuncs.pfnRegisterVariable("sdiv_sb_avatar", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.sbVitals = g_engfuncs.pfnRegisterVariable("sdiv_sb_vitals", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.sbLoss = g_engfuncs.pfnRegisterVariable("sdiv_sb_loss", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.sbSteamId = g_engfuncs.pfnRegisterVariable("sdiv_sb_steamid", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.sbScale = g_engfuncs.pfnRegisterVariable("sdiv_sb_scale", "1.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.targetInfo = g_engfuncs.pfnRegisterVariable("sdiv_target_info", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.targetPos = g_engfuncs.pfnRegisterVariable("sdiv_target_pos", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.targetStyle = g_engfuncs.pfnRegisterVariable("sdiv_target_style", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.eccoCredits = g_engfuncs.pfnRegisterVariable("sdiv_ecco_credits", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.worldMobHp = g_engfuncs.pfnRegisterVariable("sdiv_world_mob_hp", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.worldMobName = g_engfuncs.pfnRegisterVariable("sdiv_world_mob_name", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.worldMobHeight = g_engfuncs.pfnRegisterVariable("sdiv_world_mob_height", "10.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.worldDmgNum = g_engfuncs.pfnRegisterVariable("sdiv_world_dmg_num", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.dmgScale = g_engfuncs.pfnRegisterVariable("sdiv_dmg_scale", "0.82", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.dmgMotion = g_engfuncs.pfnRegisterVariable("sdiv_dmg_motion", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.dmgCritScale = g_engfuncs.pfnRegisterVariable("sdiv_dmg_crit_scale", "1.25", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.overlayScale = g_engfuncs.pfnRegisterVariable("sdiv_overlay_scale", "1.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.tiltStrength = g_engfuncs.pfnRegisterVariable("sdiv_tilt_strength", "1.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.swayStrength = g_engfuncs.pfnRegisterVariable("sdiv_sway_strength", "1.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.glitchStrength = g_engfuncs.pfnRegisterVariable("sdiv_glitch_strength", "1.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.hud1pX = g_engfuncs.pfnRegisterVariable("sdiv_hud_1p_x", "29.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.hud1pY = g_engfuncs.pfnRegisterVariable("sdiv_hud_1p_y", "70.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.hud3pX = g_engfuncs.pfnRegisterVariable("sdiv_hud_3p_x", "51.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.hud3pY = g_engfuncs.pfnRegisterVariable("sdiv_hud_3p_y", "65.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.hudScale = g_engfuncs.pfnRegisterVariable("sdiv_hud_scale", "1.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.minimapX = g_engfuncs.pfnRegisterVariable("sdiv_minimap_x", "1.8", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.minimapY = g_engfuncs.pfnRegisterVariable("sdiv_minimap_y", "2.2", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.minimapScale = g_engfuncs.pfnRegisterVariable("sdiv_minimap_scale", "1.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.railX = g_engfuncs.pfnRegisterVariable("sdiv_rail_x", "-1.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.railY = g_engfuncs.pfnRegisterVariable("sdiv_rail_y", "2.2", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.railScale = g_engfuncs.pfnRegisterVariable("sdiv_rail_scale", "1.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.squadX = g_engfuncs.pfnRegisterVariable("sdiv_squad_x", "97.2", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.squadY = g_engfuncs.pfnRegisterVariable("sdiv_squad_y", "80.5", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.squadScale = g_engfuncs.pfnRegisterVariable("sdiv_squad_scale", "1.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.wpnX = g_engfuncs.pfnRegisterVariable("sdiv_wpn_x", "97.2", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.wpnY = g_engfuncs.pfnRegisterVariable("sdiv_wpn_y", "43.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.wpnScale = g_engfuncs.pfnRegisterVariable("sdiv_wpn_scale", "1.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.notifyX = g_engfuncs.pfnRegisterVariable("sdiv_notify_x", "2.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.notifyY = g_engfuncs.pfnRegisterVariable("sdiv_notify_y", "2.4", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.centerX = g_engfuncs.pfnRegisterVariable("sdiv_center_x", "50.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.centerY = g_engfuncs.pfnRegisterVariable("sdiv_center_y", "30.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.centerScale = g_engfuncs.pfnRegisterVariable("sdiv_center_scale", "1.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.menuX = g_engfuncs.pfnRegisterVariable("sdiv_menu_x", "2.4", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.menuY = g_engfuncs.pfnRegisterVariable("sdiv_menu_y", "28.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.menuScale = g_engfuncs.pfnRegisterVariable("sdiv_menu_scale", "1.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.targetX = g_engfuncs.pfnRegisterVariable("sdiv_target_x", "50.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.targetY = g_engfuncs.pfnRegisterVariable("sdiv_target_y", "82.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.baseHp = g_engfuncs.pfnRegisterVariable("sdiv_base_hp", "100", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.baseArmor = g_engfuncs.pfnRegisterVariable("sdiv_base_armor", "100", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.grenadeWarn = g_engfuncs.pfnRegisterVariable("sdiv_grenade_warn", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.grenadeRange = g_engfuncs.pfnRegisterVariable("sdiv_grenade_range", "10.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.spdColor = g_engfuncs.pfnRegisterVariable("sdiv_spd_color", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.autoJump = g_engfuncs.pfnRegisterVariable("sdiv_autojump", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.specHud = g_engfuncs.pfnRegisterVariable("sdiv_spec_hud", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.vignette = g_engfuncs.pfnRegisterVariable("sdiv_vignette", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.vignetteAlpha = g_engfuncs.pfnRegisterVariable("sdiv_vignette_alpha", "0.55", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.reviveRing = g_engfuncs.pfnRegisterVariable("sdiv_revive_ring", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.lootBeams = g_engfuncs.pfnRegisterVariable("sdiv_loot_beams", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.lootAmmo = g_engfuncs.pfnRegisterVariable("sdiv_loot_ammo", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.lootBadge = g_engfuncs.pfnRegisterVariable("sdiv_loot_badge", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.lootWidth = g_engfuncs.pfnRegisterVariable("sdiv_loot_width", "1.15", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.lootRange = g_engfuncs.pfnRegisterVariable("sdiv_loot_range", "22.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.lootAlpha = g_engfuncs.pfnRegisterVariable("sdiv_loot_alpha", "0.85", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.dumpHudText = g_engfuncs.pfnRegisterVariable("sdiv_dump_hudtext", "0", FCVAR_CLIENTDLL);
    g_cvars.debug = g_engfuncs.pfnRegisterVariable("sdiv_debug", "0", FCVAR_CLIENTDLL);

    g_engfuncs.pfnAddCommand("sdiv_menu", CmdMenu);
    g_engfuncs.pfnAddCommand("sdiv_toggle", CmdToggle);
    g_engfuncs.pfnAddCommand("sdiv_reload_ui", CmdReloadUi);
    g_engfuncs.pfnAddCommand("sdiv_version", CmdVersion);
    g_engfuncs.pfnAddCommand("sdiv_test_isac", CmdTestIsac);
    g_engfuncs.pfnAddCommand("sdiv_test_world", CmdTestWorld);
    g_engfuncs.pfnAddCommand("sdiv_test_notify", CmdTestNotify);
    g_engfuncs.pfnAddCommand("sdiv_test_center", CmdTestCenter);
    g_engfuncs.pfnAddCommand("sdiv_test_menu", CmdTestMenu);
    g_engfuncs.pfnAddCommand("sdiv_test_vote", CmdTestVote);
    g_engfuncs.pfnAddCommand("sdiv_test_chat", CmdTestChat);
    g_engfuncs.pfnAddCommand("sdiv_test_scoreboard", CmdTestScoreboard);
    g_engfuncs.pfnAddCommand("sdiv_test_pickup", CmdTestPickup);
    g_engfuncs.pfnAddCommand("sdiv_test_hev", CmdTestHev);
    g_engfuncs.pfnAddCommand("sdiv_test_damage", CmdTestDamage);
    g_engfuncs.pfnAddCommand("sdiv_test_grenade", CmdTestGrenade);
    g_engfuncs.pfnAddCommand("sdiv_test_vfx", CmdTestVfx);
    g_engfuncs.pfnAddCommand("sdiv_test_widget", CmdTestWidget);
    g_engfuncs.pfnAddCommand("sdiv_reset_layout", CmdResetLayout);
    g_engfuncs.pfnAddCommand("sdiv_preset_name", CmdPresetName);
}

bool IsPluginEnabled() { return !g_cvars.enable || g_cvars.enable->value != 0.0f; }
int GetLangMode() { return std::clamp(g_cvars.lang ? static_cast<int>(g_cvars.lang->value) : 0, 0, 2); }
bool IsVitalsEnabled() { return IsPluginEnabled() && (!g_cvars.vitals || g_cvars.vitals->value != 0.0f); }
bool IsHideVanillaEnabled() { return IsPluginEnabled() && (!g_cvars.hideVanilla || g_cvars.hideVanilla->value != 0.0f); }
bool IsCrosshairAmmoEnabled() { return IsPluginEnabled() && (!g_cvars.crosshairAmmo || g_cvars.crosshairAmmo->value != 0.0f); }
bool IsDamageArcEnabled() { return IsPluginEnabled() && (!g_cvars.damageArc || g_cvars.damageArc->value != 0.0f); }
bool IsDivisionCrosshairEnabled() { return IsPluginEnabled() && (g_cvars.divisionCrosshair && g_cvars.divisionCrosshair->value != 0.0f); }
int GetCrosshairStyle() { return std::clamp(g_cvars.xhairStyle ? static_cast<int>(g_cvars.xhairStyle->value) : 0, 0, 4); }
int GetCrosshairColor() { return std::clamp(g_cvars.xhairColor ? static_cast<int>(g_cvars.xhairColor->value) : 0, 0, 6); }
float GetCrosshairSize() { return std::clamp(g_cvars.xhairSize ? g_cvars.xhairSize->value : 7.0f, 2.0f, 18.0f); }
float GetCrosshairThick() { return std::clamp(g_cvars.xhairThick ? g_cvars.xhairThick->value : 0.90f, 0.5f, 3.0f); }
float GetCrosshairGap() { return std::clamp(g_cvars.xhairGap ? g_cvars.xhairGap->value : 5.0f, 1.0f, 18.0f); }
bool IsCrosshairDotEnabled() { return !g_cvars.xhairDot || g_cvars.xhairDot->value != 0.0f; }
bool IsCrosshairOutlineEnabled() { return !g_cvars.xhairOutline || g_cvars.xhairOutline->value != 0.0f; }
bool IsCrosshairDynamicEnabled() { return !g_cvars.xhairDynamic || g_cvars.xhairDynamic->value != 0.0f; }
float GetCrosshairAlpha() { return std::clamp(g_cvars.xhairAlpha ? g_cvars.xhairAlpha->value : 0.95f, 0.20f, 1.0f); }
int GetArcPos() { return std::clamp(g_cvars.arcPos ? static_cast<int>(g_cvars.arcPos->value) : 0, 0, 7); }
int GetArcColor() { return std::clamp(g_cvars.arcColor ? static_cast<int>(g_cvars.arcColor->value) : 1, 0, 6); }
float GetArcRadius() { return std::clamp(g_cvars.arcRadius ? g_cvars.arcRadius->value : 25.0f, 16.0f, 48.0f); }
float GetArcThick() { return std::clamp(g_cvars.arcThick ? g_cvars.arcThick->value : 2.0f, 1.0f, 4.0f); }
float GetArcAlpha() { return std::clamp(g_cvars.arcAlpha ? g_cvars.arcAlpha->value : 0.95f, 0.20f, 1.0f); }
bool IsHitmarkerEnabled() { return IsPluginEnabled() && (!g_cvars.hitmarker || g_cvars.hitmarker->value != 0.0f); }
int GetHitmarkerStyle() { return std::clamp(g_cvars.hitmarkerStyle ? static_cast<int>(g_cvars.hitmarkerStyle->value) : 0, 0, 2); }
bool IsWeaponSelectorEnabled() { return IsPluginEnabled() && (!g_cvars.wpnSelector || g_cvars.wpnSelector->value != 0.0f); }
int GetWeaponSelectorCols() { return std::clamp(g_cvars.wpnCols ? static_cast<int>(g_cvars.wpnCols->value) : 4, 2, 6); }
bool IsWeaponCardEnabled() { return IsPluginEnabled() && (!g_cvars.wpnCard || g_cvars.wpnCard->value != 0.0f); }
float GetWpnSelXPercent() { return std::clamp(g_cvars.wpnSelX ? g_cvars.wpnSelX->value : 50.0f, 15.0f, 85.0f); }
float GetWpnSelYPercent() { return std::clamp(g_cvars.wpnSelY ? g_cvars.wpnSelY->value : 4.5f, 1.0f, 75.0f); }
float GetWpnSelScale() { return std::clamp((g_cvars.wpnSelScale ? g_cvars.wpnSelScale->value : 1.0f) * GetEffectiveOverlayScale(), 0.65f, 1.85f); }
bool IsPickupFeedEnabled() { return IsPluginEnabled() && (!g_cvars.pickup || g_cvars.pickup->value != 0.0f); }
float GetPickupXPercent() { return std::clamp(g_cvars.pickupX ? g_cvars.pickupX->value : 97.2f, 0.5f, 99.0f); }
float GetPickupYPercent() { return std::clamp(g_cvars.pickupY ? g_cvars.pickupY->value : 96.8f, 20.0f, 99.0f); }
float GetPickupScale() { return std::clamp((g_cvars.pickupScale ? g_cvars.pickupScale->value : 0.92f) * GetOverlayScale(), 0.65f, 1.65f); }
bool IsHevStatusEnabled() { return IsPluginEnabled() && (!g_cvars.hevStatus || g_cvars.hevStatus->value != 0.0f); }
bool IsIsacEnabled() { return IsPluginEnabled() && (!g_cvars.isac || g_cvars.isac->value != 0.0f); }
float GetIsacXPercent() { return std::clamp(g_cvars.isacX ? g_cvars.isacX->value : 50.0f, 15.0f, 85.0f); }
float GetIsacYPercent() { return std::clamp(g_cvars.isacY ? g_cvars.isacY->value : 2.4f, 0.8f, 82.0f); }
float GetIsacScale() { return std::clamp((g_cvars.isacScale ? g_cvars.isacScale->value : 1.0f) * GetEffectiveOverlayScale(), 0.65f, 2.05f); }
bool IsBridgeEnabled() { return IsPluginEnabled() && (!g_cvars.bridge || g_cvars.bridge->value != 0.0f); }
bool IsLegacyMapIsacEnabled() { return IsIsacEnabled() && (!g_cvars.legacyMapIsac || g_cvars.legacyMapIsac->value != 0.0f); }
bool IsBlurEnabled() { return !g_cvars.blur || g_cvars.blur->value != 0.0f; }
float GetGlassAlpha() { return std::clamp(g_cvars.glassAlpha ? g_cvars.glassAlpha->value : 0.60f, 0.15f, 0.95f); }
bool IsSquad2dEnabled() { return IsPluginEnabled() && (!g_cvars.squad2d || g_cvars.squad2d->value != 0.0f); }
bool IsSquad3dEnabled() { return IsPluginEnabled() && (!g_cvars.squad3d || g_cvars.squad3d->value != 0.0f); }
int GetSquadMaxCount() { return std::clamp(g_cvars.squadMax ? static_cast<int>(g_cvars.squadMax->value) : 4, 0, 32); }
int GetTm3dWallMode() { return std::clamp(g_cvars.tm3dWall ? static_cast<int>(g_cvars.tm3dWall->value) : 1, 0, 2); }
int GetTm3dDistMode() { return std::clamp(g_cvars.tm3dDistMode ? static_cast<int>(g_cvars.tm3dDistMode->value) : 0, 0, 2); }
bool IsTm3dBarsEnabled() { return !g_cvars.tm3dBars || g_cvars.tm3dBars->value != 0.0f; }
bool IsTm3dDiamondEnabled() { return !g_cvars.tm3dDiamond || g_cvars.tm3dDiamond->value != 0.0f; }
bool IsTm3dStackEnabled() { return !g_cvars.tm3dStack || g_cvars.tm3dStack->value != 0.0f; }
int GetTm3dMaxCount() { return std::clamp(g_cvars.tm3dMax ? static_cast<int>(g_cvars.tm3dMax->value) : 8, 1, 16); }
float GetTm3dRangeMeters() { return std::clamp(g_cvars.tm3dRange ? g_cvars.tm3dRange->value : 200.0f, 15.0f, 200.0f); }
float GetTm3dScale() { return std::clamp(g_cvars.tm3dScale ? g_cvars.tm3dScale->value : 1.0f, 0.70f, 1.50f); }
float GetTm3dAlpha() { return std::clamp(g_cvars.tm3dAlpha ? g_cvars.tm3dAlpha->value : 0.95f, 0.35f, 1.00f); }
float GetTm3dHeightPx() { return std::clamp(g_cvars.tm3dHeight ? g_cvars.tm3dHeight->value : 6.0f, -10.0f, 36.0f); }
bool IsAllyGlowEnabled() { return IsPluginEnabled() && (!g_cvars.allyGlow || g_cvars.allyGlow->value != 0.0f); }
int GetAllyGlowMode() { return std::clamp(g_cvars.allyGlowMode ? static_cast<int>(g_cvars.allyGlowMode->value) : 0, 0, 2); }
int GetAllyGlowColorMode() { return std::clamp(g_cvars.allyGlowColor ? static_cast<int>(g_cvars.allyGlowColor->value) : 0, 0, 2); }
float GetAllyGlowMaxDistMeters() { return std::clamp(g_cvars.allyGlowDist ? g_cvars.allyGlowDist->value : 80.0f, 10.0f, 200.0f); }
float GetAllyGlowThick() { return std::clamp(g_cvars.allyGlowThick ? g_cvars.allyGlowThick->value : 12.0f, 4.0f, 32.0f); }
bool IsAllyGlowWallDistEnabled() { return IsAllyGlowEnabled() && (!g_cvars.allyGlowWallDist || g_cvars.allyGlowWallDist->value != 0.0f); }
bool IsMinimapEnabled() { return IsPluginEnabled() && (!g_cvars.minimap || g_cvars.minimap->value != 0.0f); }
bool IsMinimapLidarEnabled() { return IsMinimapEnabled() && (!g_cvars.minimapLidar || g_cvars.minimapLidar->value != 0.0f); }
int GetMinimapRangePreset() { return std::clamp(g_cvars.minimapRange ? static_cast<int>(g_cvars.minimapRange->value) : 1, 0, 2); }
int GetMinimapRangeMeters() {
    static constexpr int kMeters[3] = {25, 40, 60};
    return kMeters[GetMinimapRangePreset()];
}
float GetMinimapRangeUnits() {
    static constexpr float kUnits[3] = {1000.0f, 1600.0f, 2400.0f};
    return kUnits[GetMinimapRangePreset()];
}
float GetMinimapLidarAlpha() { return std::clamp(g_cvars.minimapLidarAlpha ? g_cvars.minimapLidarAlpha->value : 0.90f, 0.25f, 1.50f); }
bool IsPvpRogueEnabled() { return IsPluginEnabled() && (!g_cvars.pvpRogue || g_cvars.pvpRogue->value != 0.0f); }
bool IsHideSpecEnabled() { return !g_cvars.hideSpec || g_cvars.hideSpec->value != 0.0f; }
bool IsNotifyEnabled() { return IsPluginEnabled() && (!g_cvars.notify || g_cvars.notify->value != 0.0f); }
int GetNotifyStyle() { return std::clamp(g_cvars.notifyStyle ? static_cast<int>(g_cvars.notifyStyle->value) : 0, 0, 1); }
bool IsCenterPrintEnabled() { return IsPluginEnabled() && (!g_cvars.centerPrint || g_cvars.centerPrint->value != 0.0f); }
int GetCenterPrintStyle() { return std::clamp(g_cvars.centerStyle ? static_cast<int>(g_cvars.centerStyle->value) : 1, 0, 1); }
bool IsTextMenuEnabled() { return IsPluginEnabled() && (!g_cvars.textMenu || g_cvars.textMenu->value != 0.0f); }
int GetTextMenuStyle() { return std::clamp(g_cvars.menuStyle ? static_cast<int>(g_cvars.menuStyle->value) : 1, 0, 1); }
bool IsVoteEnabled() { return IsPluginEnabled() && (!g_cvars.vote || g_cvars.vote->value != 0.0f); }
float GetVoteXPercent() { return std::clamp(g_cvars.voteX ? g_cvars.voteX->value : 2.4f, 0.8f, 78.0f); }
float GetVoteYPercent() { return std::clamp(g_cvars.voteY ? g_cvars.voteY->value : 19.5f, 2.0f, 82.0f); }
float GetVoteScale() { return std::clamp((g_cvars.voteScale ? g_cvars.voteScale->value : 1.0f) * GetEffectiveOverlayScale(), 0.65f, 2.05f); }
bool IsChatEnabled() { return IsPluginEnabled() && (!g_cvars.chat || g_cvars.chat->value != 0.0f); }
int GetChatIdleStyle() { return std::clamp(g_cvars.chatIdleStyle ? static_cast<int>(g_cvars.chatIdleStyle->value) : 0, 0, 1); }
int GetChatTimeMode() { return std::clamp(g_cvars.chatTime ? static_cast<int>(g_cvars.chatTime->value) : 1, 0, 2); }
bool IsChatChanEnabled() { return !g_cvars.chatChan || g_cvars.chatChan->value != 0.0f; }
bool IsChatDiamondEnabled() { return !g_cvars.chatDiamond || g_cvars.chatDiamond->value != 0.0f; }
int GetChatMaxLines() { return std::clamp(g_cvars.chatLines ? static_cast<int>(g_cvars.chatLines->value) : 6, 4, 12); }
float GetChatFadeSec() { return std::clamp(g_cvars.chatFade ? g_cvars.chatFade->value : 12.0f, 5.0f, 30.0f); }
float GetChatWidthDp() { return std::clamp(g_cvars.chatWidth ? g_cvars.chatWidth->value : 430.0f, 320.0f, 640.0f); }
float GetChatFontDp() { return std::clamp(g_cvars.chatFont ? g_cvars.chatFont->value : 16.0f, 13.0f, 24.0f); }
float GetChatAlpha() { return std::clamp(g_cvars.chatAlpha ? g_cvars.chatAlpha->value : 0.62f, 0.25f, 0.90f); }
float GetChatScale() { return std::clamp((g_cvars.chatScale ? g_cvars.chatScale->value : 1.10f) * GetOverlayScale(), 0.75f, 1.80f); }
float GetChatXPercent() { return std::clamp(g_cvars.chatX ? g_cvars.chatX->value : 1.8f, 0.5f, 75.0f); }
float GetChatYPercent() { return std::clamp(g_cvars.chatY ? g_cvars.chatY->value : 87.5f, 20.0f, 98.0f); }
bool IsScoreboardEnabled() { return IsPluginEnabled() && (!g_cvars.scoreboard || g_cvars.scoreboard->value != 0.0f); }
bool IsScoreboardAvatarEnabled() { return !g_cvars.sbAvatar || g_cvars.sbAvatar->value != 0.0f; }
bool IsScoreboardVitalsEnabled() { return !g_cvars.sbVitals || g_cvars.sbVitals->value != 0.0f; }
bool IsScoreboardLossEnabled() { return !g_cvars.sbLoss || g_cvars.sbLoss->value != 0.0f; }
int GetScoreboardSteamIdMode() { return std::clamp(g_cvars.sbSteamId ? static_cast<int>(g_cvars.sbSteamId->value) : 1, 0, 2); }
float GetScoreboardScale() { return std::clamp(g_cvars.sbScale ? g_cvars.sbScale->value : 1.0f, 0.70f, 1.25f); }
int GetTargetInfoMode() { return IsPluginEnabled() ? std::clamp(g_cvars.targetInfo ? static_cast<int>(g_cvars.targetInfo->value) : 1, 0, 2) : 0; }
int GetTargetInfoPos() { return std::clamp(g_cvars.targetPos ? static_cast<int>(g_cvars.targetPos->value) : 0, 0, 3); }
int GetTargetInfoStyle() { return std::clamp(g_cvars.targetStyle ? static_cast<int>(g_cvars.targetStyle->value) : 0, 0, 1); }
bool IsEccoCreditsEnabled() { return IsPluginEnabled() && (!g_cvars.eccoCredits || g_cvars.eccoCredits->value != 0.0f); }
bool IsWorldMobHpEnabled() { return IsPluginEnabled() && (!g_cvars.worldMobHp || g_cvars.worldMobHp->value != 0.0f); }
bool IsWorldMobNameEnabled() { return IsWorldMobHpEnabled() && (!g_cvars.worldMobName || g_cvars.worldMobName->value != 0.0f); }
float GetWorldMobHeightPx() { return std::clamp(g_cvars.worldMobHeight ? g_cvars.worldMobHeight->value : 10.0f, -10.0f, 40.0f); }
bool IsWorldDmgNumEnabled() { return IsPluginEnabled() && (!g_cvars.worldDmgNum || g_cvars.worldDmgNum->value != 0.0f); }
float GetDmgNumScale() { return std::clamp(g_cvars.dmgScale ? g_cvars.dmgScale->value : 0.82f, 0.45f, 1.60f); }
int GetDmgNumMotion() { return std::clamp(g_cvars.dmgMotion ? static_cast<int>(g_cvars.dmgMotion->value) : 0, 0, 3); }
float GetDmgCritScale() { return std::clamp(g_cvars.dmgCritScale ? g_cvars.dmgCritScale->value : 1.25f, 1.0f, 1.85f); }
float GetOverlayScale() { return std::clamp(g_cvars.overlayScale ? g_cvars.overlayScale->value : 1.0f, 0.60f, 1.60f); }
float GetEffectiveOverlayScale() { return std::clamp(GetOverlayScale() * 1.20f, 0.72f, 1.95f); }
bool IsDumpHudTextEnabled() { return g_cvars.dumpHudText && g_cvars.dumpHudText->value != 0.0f; }
bool IsDebugEnabled() { return g_cvars.debug && g_cvars.debug->value != 0.0f; }
const char* GetSlotsConfig() { return (g_cvars.slots && g_cvars.slots->string && g_cvars.slots->string[0]) ? g_cvars.slots->string : "hp,ap,fl,spd"; }
float GetTiltStrength() { return std::clamp(g_cvars.tiltStrength ? g_cvars.tiltStrength->value : 1.0f, 0.0f, 2.0f); }
float GetSwayStrength() { return std::clamp(g_cvars.swayStrength ? g_cvars.swayStrength->value : 1.0f, 0.0f, 2.0f); }
float GetGlitchStrength() { return std::clamp(g_cvars.glitchStrength ? g_cvars.glitchStrength->value : 1.0f, 0.0f, 1.8f); }
float GetHud1pXPercent() { return std::clamp(g_cvars.hud1pX ? g_cvars.hud1pX->value : 29.0f, 2.0f, 88.0f); }
float GetHud1pYPercent() { return std::clamp(g_cvars.hud1pY ? g_cvars.hud1pY->value : 70.0f, 5.0f, 92.0f); }
float GetHud3pXPercent() { return std::clamp(g_cvars.hud3pX ? g_cvars.hud3pX->value : 51.0f, 2.0f, 88.0f); }
float GetHud3pYPercent() { return std::clamp(g_cvars.hud3pY ? g_cvars.hud3pY->value : 65.0f, 5.0f, 92.0f); }
float GetHudScale() { return std::clamp(g_cvars.hudScale ? g_cvars.hudScale->value : 1.0f, 0.60f, 1.55f); }
float GetMinimapXPercent() { return std::clamp(g_cvars.minimapX ? g_cvars.minimapX->value : 1.8f, 0.5f, 90.0f); }
float GetMinimapYPercent() { return std::clamp(g_cvars.minimapY ? g_cvars.minimapY->value : 2.2f, 0.5f, 86.0f); }
float GetMinimapScale() { return std::clamp((g_cvars.minimapScale ? g_cvars.minimapScale->value : 1.0f) * GetEffectiveOverlayScale(), 0.70f, 2.00f); }
bool IsRailAutoX() { return !g_cvars.railX || g_cvars.railX->value < 0.0f; }
float GetRailXPercent() { return std::clamp(g_cvars.railX ? g_cvars.railX->value : 12.0f, 0.5f, 80.0f); }
float GetRailYPercent() { return std::clamp(g_cvars.railY ? g_cvars.railY->value : 2.2f, 0.5f, 85.0f); }
float GetRailScale() { return std::clamp((g_cvars.railScale ? g_cvars.railScale->value : 1.0f) * GetEffectiveOverlayScale(), 0.65f, 2.05f); }
float GetSquadXPercent() { return std::clamp(g_cvars.squadX ? g_cvars.squadX->value : 97.2f, 20.0f, 99.0f); }
float GetSquadYPercent() { return std::clamp(g_cvars.squadY ? g_cvars.squadY->value : 80.5f, 20.0f, 96.0f); }
float GetSquadScale() { return std::clamp((g_cvars.squadScale ? g_cvars.squadScale->value : 1.0f) * GetEffectiveOverlayScale(), 0.65f, 2.05f); }
float GetWpnXPercent() { return std::clamp(g_cvars.wpnX ? g_cvars.wpnX->value : 97.2f, 22.0f, 99.0f); }
float GetWpnYPercent() { return std::clamp(g_cvars.wpnY ? g_cvars.wpnY->value : 43.0f, 5.0f, 85.0f); }
float GetWpnScale() { return std::clamp((g_cvars.wpnScale ? g_cvars.wpnScale->value : 1.0f) * GetEffectiveOverlayScale(), 0.65f, 2.05f); }
float GetNotifyXPercent() { return std::clamp(g_cvars.notifyX ? g_cvars.notifyX->value : 2.0f, 1.0f, 75.0f); }
float GetNotifyYPercent() { return std::clamp(g_cvars.notifyY ? g_cvars.notifyY->value : 2.4f, 1.0f, 85.0f); }
float GetCenterXPercent() { return std::clamp(g_cvars.centerX ? g_cvars.centerX->value : 50.0f, 15.0f, 85.0f); }
float GetCenterYPercent() { return std::clamp(g_cvars.centerY ? g_cvars.centerY->value : 30.0f, 8.0f, 82.0f); }
float GetCenterScale() { return std::clamp((g_cvars.centerScale ? g_cvars.centerScale->value : 1.0f) * GetEffectiveOverlayScale(), 0.65f, 2.05f); }
float GetTextMenuXPercent() { return std::clamp(g_cvars.menuX ? g_cvars.menuX->value : 2.4f, 1.0f, 75.0f); }
float GetTextMenuYPercent() { return std::clamp(g_cvars.menuY ? g_cvars.menuY->value : 28.0f, 5.0f, 78.0f); }
float GetTextMenuScale() { return std::clamp((g_cvars.menuScale ? g_cvars.menuScale->value : 1.0f) * GetEffectiveOverlayScale(), 0.65f, 2.05f); }
float GetTargetInfoXPercent() { return std::clamp(g_cvars.targetX ? g_cvars.targetX->value : 50.0f, 15.0f, 85.0f); }
float GetTargetInfoYPercent() { return std::clamp(g_cvars.targetY ? g_cvars.targetY->value : 82.0f, 10.0f, 94.0f); }
int GetBaseMaxHealth() { int v = g_cvars.baseHp ? static_cast<int>(g_cvars.baseHp->value) : 100; return v > 0 ? v : 100; }
int GetBaseMaxArmor() { int v = g_cvars.baseArmor ? static_cast<int>(g_cvars.baseArmor->value) : 100; return v > 0 ? v : 100; }
bool IsGrenadeWarnEnabled() { return IsPluginEnabled() && (!g_cvars.grenadeWarn || g_cvars.grenadeWarn->value != 0.0f); }
float GetGrenadeWarnRangeMeters() { return std::clamp(g_cvars.grenadeRange ? g_cvars.grenadeRange->value : 10.0f, 4.0f, 25.0f); }
bool IsSpdColorEnabled() { return !g_cvars.spdColor || g_cvars.spdColor->value != 0.0f; }
bool IsAutoJumpEnabled() { return IsPluginEnabled() && (g_cvars.autoJump && g_cvars.autoJump->value != 0.0f); }
bool IsSpecHudEnabled() { return IsPluginEnabled() && (!g_cvars.specHud || g_cvars.specHud->value != 0.0f); }
bool IsVignetteEnabled() { return IsPluginEnabled() && (!g_cvars.vignette || g_cvars.vignette->value != 0.0f); }
float GetVignetteAlpha() { return std::clamp(g_cvars.vignetteAlpha ? g_cvars.vignetteAlpha->value : 0.55f, 0.15f, 1.00f); }
bool IsReviveRingEnabled() { return IsPluginEnabled() && (!g_cvars.reviveRing || g_cvars.reviveRing->value != 0.0f); }
bool IsLootBeamsEnabled() { return IsPluginEnabled() && (!g_cvars.lootBeams || g_cvars.lootBeams->value != 0.0f); }
bool IsLootAmmoEnabled() { return IsLootBeamsEnabled() && (!g_cvars.lootAmmo || g_cvars.lootAmmo->value != 0.0f); }
bool IsLootBadgeEnabled() { return IsLootBeamsEnabled() && (!g_cvars.lootBadge || g_cvars.lootBadge->value != 0.0f); }
float GetLootBeamWidth() { return std::clamp(g_cvars.lootWidth ? g_cvars.lootWidth->value : 1.15f, 0.65f, 1.60f); }
float GetLootBeamRangeMeters() { return std::clamp(g_cvars.lootRange ? g_cvars.lootRange->value : 22.0f, 8.0f, 45.0f); }
float GetLootBeamAlpha() { return std::clamp(g_cvars.lootAlpha ? g_cvars.lootAlpha->value : 0.85f, 0.25f, 1.00f); }

namespace {

std::string GetPresetsIniPath() {
    const std::string root = GetAssetRootDir();
    return root.empty() ? std::string() : (root + "\\presets.ini");
}

static constexpr const char* kPresetFloatCvars[] = {
    "sdiv_vitals", "sdiv_hide_vanilla", "sdiv_hide_spec", "sdiv_crosshair_ammo", "sdiv_damage_arc",
    "sdiv_crosshair", "sdiv_xhair_style", "sdiv_xhair_color", "sdiv_xhair_size", "sdiv_xhair_thick",
    "sdiv_xhair_gap", "sdiv_xhair_dot", "sdiv_xhair_outline", "sdiv_xhair_dynamic", "sdiv_xhair_alpha",
    "sdiv_arc_pos", "sdiv_arc_color", "sdiv_arc_radius", "sdiv_arc_thick", "sdiv_arc_alpha",
    "sdiv_hitmarker", "sdiv_hitmarker_style", "sdiv_wpn_selector", "sdiv_wpn_cols", "sdiv_wpn_card",
    "sdiv_wpnsel_x", "sdiv_wpnsel_y", "sdiv_wpnsel_scale", "sdiv_pickup", "sdiv_pickup_x",
    "sdiv_pickup_y", "sdiv_pickup_scale", "sdiv_hev_status", "sdiv_blur", "sdiv_glass_alpha",
    "sdiv_minimap", "sdiv_minimap_lidar", "sdiv_minimap_range", "sdiv_minimap_lidar_alpha",
    "sdiv_minimap_x", "sdiv_minimap_y", "sdiv_minimap_scale", "sdiv_rail_x", "sdiv_rail_y",
    "sdiv_rail_scale", "sdiv_squad_2d", "sdiv_squad_max", "sdiv_squad_3d", "sdiv_pvp_rogue",
    "sdiv_tm3d_wall", "sdiv_tm3d_dist_mode", "sdiv_tm3d_bars", "sdiv_tm3d_diamond", "sdiv_tm3d_stack",
    "sdiv_tm3d_max", "sdiv_tm3d_range", "sdiv_tm3d_scale", "sdiv_tm3d_alpha", "sdiv_tm3d_height",
    "sdiv_ally_glow", "sdiv_ally_glow_mode", "sdiv_ally_glow_color", "sdiv_ally_glow_dist",
    "sdiv_ally_glow_thick", "sdiv_ally_glow_walldist", "sdiv_isac", "sdiv_isac_x", "sdiv_isac_y",
    "sdiv_isac_scale", "sdiv_notify", "sdiv_notify_style", "sdiv_center", "sdiv_center_style",
    "sdiv_textmenu", "sdiv_textmenu_style", "sdiv_vote", "sdiv_vote_x", "sdiv_vote_y",
    "sdiv_vote_scale", "sdiv_chat", "sdiv_chat_idle_style", "sdiv_chat_time", "sdiv_chat_chan",
    "sdiv_chat_diamond", "sdiv_chat_lines", "sdiv_chat_fade", "sdiv_chat_width", "sdiv_chat_font",
    "sdiv_chat_alpha", "sdiv_chat_scale", "sdiv_chat_x", "sdiv_chat_y", "sdiv_scoreboard",
    "sdiv_sb_avatar", "sdiv_sb_vitals", "sdiv_sb_loss", "sdiv_sb_steamid", "sdiv_sb_scale",
    "sdiv_target_info", "sdiv_target_pos", "sdiv_target_style", "sdiv_ecco_credits",
    "sdiv_grenade_warn", "sdiv_grenade_range", "sdiv_spd_color", "sdiv_spec_hud",
    "sdiv_vignette", "sdiv_vignette_alpha", "sdiv_revive_ring", "sdiv_loot_beams", "sdiv_loot_ammo",
    "sdiv_loot_badge", "sdiv_loot_width", "sdiv_loot_range", "sdiv_loot_alpha", "sdiv_hud_1p_x", "sdiv_hud_1p_y", "sdiv_hud_3p_x",
    "sdiv_hud_3p_y", "sdiv_hud_scale", "sdiv_squad_x", "sdiv_squad_y", "sdiv_squad_scale",
    "sdiv_wpn_x", "sdiv_wpn_y", "sdiv_wpn_scale", "sdiv_center_x", "sdiv_center_y",
    "sdiv_center_scale", "sdiv_menu_x", "sdiv_menu_y", "sdiv_menu_scale", "sdiv_overlay_scale",
    "sdiv_tilt_strength", "sdiv_sway_strength", "sdiv_glitch_strength"
};

using PresetIniMap = std::map<std::string, std::map<std::string, std::string>>;

PresetIniMap ReadPresetsIniFile(const std::string& path) {
    PresetIniMap sections;
    std::ifstream in(path);
    std::string curSec;
    std::string line;
    while (in.is_open() && std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        if (line.front() == '[' && line.back() == ']') {
            curSec = line.substr(1, line.size() - 2);
            continue;
        }
        size_t eq = line.find('=');
        if (!curSec.empty() && eq != std::string::npos) {
            sections[curSec][line.substr(0, eq)] = line.substr(eq + 1);
        }
    }
    return sections;
}

bool WritePresetsIniFile(const std::string& path, const PresetIniMap& sections) {
    std::ofstream out(path, std::ios::out | std::ios::trunc);
    if (!out.is_open()) return false;
    out << "# ProjectSvenDivision User Presets (presets.ini)\n";
    for (const auto& sec : sections) {
        out << "\n[" << sec.first << "]\n";
        for (const auto& kv : sec.second) {
            out << kv.first << "=" << kv.second << "\n";
        }
    }
    return true;
}

std::string SanitizePresetName(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (char c : raw) {
        if (c == '\r' || c == '\n' || c == '=' || c == '[' || c == ']') continue;
        out.push_back(c);
        if (out.size() >= 36) break;
    }
    while (!out.empty() && out.front() == ' ') out.erase(out.begin());
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

} // namespace

bool HasUserPreset(int slot) {
    if (slot < 1 || slot > 4) return false;
    const std::string path = GetPresetsIniPath();
    if (path.empty()) return false;
    auto sections = ReadPresetsIniFile(path);
    auto it = sections.find("slot" + std::to_string(slot));
    if (it == sections.end()) return false;
    // A slot counts as saved if it has at least one sdiv_* key stored
    for (const auto& kv : it->second) {
        if (kv.first.rfind("sdiv_", 0) == 0) return true;
    }
    return false;
}

std::string GetUserPresetName(int slot) {
    if (slot < 1 || slot > 4) return {};
    const std::string path = GetPresetsIniPath();
    if (!path.empty()) {
        auto sections = ReadPresetsIniFile(path);
        auto it = sections.find("slot" + std::to_string(slot));
        if (it != sections.end()) {
            auto nit = it->second.find("name");
            if (nit != it->second.end() && !nit->second.empty()) {
                return nit->second;
            }
        }
    }
    const bool hasSaved = HasUserPreset(slot);
    if (hasSaved) {
        return TrStr("preset.default_name", "\xE8\x87\xAA\xE5\xAE\x9A\xE4\xB9\x89\xE9\x85\x8D\xE7\xBD\xAE") + " #" + std::to_string(slot);
    }
    return TrStr("preset.empty_slot", "\xE7\xA9\xBA\xE6\xA7\xBD\xE4\xBD\x8D") + " #" + std::to_string(slot);
}

bool SetUserPresetName(int slot, const std::string& name) {
    if (slot < 1 || slot > 4) return false;
    const std::string path = GetPresetsIniPath();
    if (path.empty()) return false;
    auto sections = ReadPresetsIniFile(path);
    const std::string secName = "slot" + std::to_string(slot);
    std::string clean = SanitizePresetName(name);
    if (clean.empty()) {
        sections[secName].erase("name");
    } else {
        sections[secName]["name"] = clean;
    }
    return WritePresetsIniFile(path, sections);
}

bool SaveUserPreset(int slot) {
    if (slot < 1 || slot > 4 || !g_engfuncs.pfnGetCvarFloat) return false;
    const std::string path = GetPresetsIniPath();
    if (path.empty()) return false;

    auto sections = ReadPresetsIniFile(path);
    const std::string secName = "slot" + std::to_string(slot);
    std::string prevName;
    if (auto it = sections.find(secName); it != sections.end()) {
        if (auto nit = it->second.find("name"); nit != it->second.end()) {
            prevName = nit->second;
        }
    }

    auto& dst = sections[secName];
    dst.clear();
    if (!prevName.empty()) {
        dst["name"] = prevName;
    }
    for (const char* name : kPresetFloatCvars) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.3f", g_engfuncs.pfnGetCvarFloat(name));
        dst[name] = buf;
    }
    dst["sdiv_slots"] = GetSlotsConfig();

    if (!WritePresetsIniFile(path, sections)) return false;
    Log("Saved user preset slot %d to presets.ini.\n", slot);
    return true;
}

bool LoadUserPreset(int slot) {
    if (slot < 1 || slot > 4) return false;
    const std::string path = GetPresetsIniPath();
    if (path.empty()) return false;
    auto sections = ReadPresetsIniFile(path);
    auto it = sections.find("slot" + std::to_string(slot));
    if (it == sections.end()) return false;

    int applied = 0;
    for (const auto& kv : it->second) {
        if (kv.first == "sdiv_slots") {
            SetCvarString("sdiv_slots", kv.second.c_str());
            ++applied;
        } else if (kv.first.rfind("sdiv_", 0) == 0) {
            SetCvarFloat(kv.first.c_str(), static_cast<float>(std::atof(kv.second.c_str())));
            ++applied;
        }
    }
    if (applied > 0) {
        Log("Loaded user preset slot %d (%d settings).\n", slot, applied);
        return true;
    }
    return false;
}

void Log(const char* fmt, ...) {
    char buf[1024];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);

    AppendLogLine("[SvenDivision] ", buf);

    if (g_consoleReady && g_engfuncs.Con_Printf) {
        g_engfuncs.Con_Printf("[SvenDivision] %s", buf);
    } else {
        OutputDebugStringA("[SvenDivision] ");
        OutputDebugStringA(buf);
    }
}

void DebugLog(const char* fmt, ...) {
    if (!IsDebugEnabled()) {
        return;
    }
    char buf[1024];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);

    AppendLogLine("[SvenDivision][DBG] ", buf);

    if (g_consoleReady && g_engfuncs.Con_Printf) {
        g_engfuncs.Con_Printf("[SvenDivision][DBG] %s", buf);
    }
}

} // namespace sdiv
