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
    Log("Reloading UI documents, stylesheets, language pack, and chat_colors.ini...\n");
    SystemUiRouter::Instance().LoadFriendChatColors();
    UiHost::Instance().RequestReload();
}

void CmdVersion() {
    Log("ProjectSvenDivision v0.9.0 (Division 2 Full HUD + Circular LiDAR Minimap + Per-Module Crisp Scaling + GUI Editor)\n");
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
void CmdTestBoss() { TriggerSampleBoss(); }
void CmdTestXp() { TriggerSampleXp(); }
void CmdTestLevelUp() { TriggerSampleLevelUp(); }
void CmdTestHit() { TriggerSampleHit(); }
void CmdTestHudBus() { TriggerSampleWeaponSpec(); }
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
void CmdResetLayout() { ResetLayoutCvarsToDefault(); }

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

void TriggerSampleBoss() {
    double now = GetHudState().elapsedTime;
    auto& br = ServerBridge::Instance();
    if (IsChineseLang()) {
        br.HandleServerPacket("BOSS|0|2|[\xE7\x8B\x82\xE6\x9A\xB4] [\xE6\x8A\xA4\xE7\x9B\xBE]|Gargantua Prime|6420|10000", now, false);
        br.HandleServerPacket("BOSS|1|2|[\xE5\x90\xB8\xE8\xA1\x80]|Heavy Gunner|2180|8500", now, false);
    } else {
        br.HandleServerPacket("BOSS|0|2|[FURY] [SHIELD]|Gargantua Prime|6420|10000", now, false);
        br.HandleServerPacket("BOSS|1|2|[LEECH]|Heavy Gunner|2180|8500", now, false);
    }
    br.HandleServerPacket("BRANK|M0N5T3R_null:4820;Agent_Kestrel:2190;SHD_Vanguard:1040", now, false);
    Log("Dispatched sample Division 2 BossHP + Top3 DPS overlay.\n");
}

void TriggerSampleXp() {
    double now = GetHudState().elapsedTime;
    auto& br = ServerBridge::Instance();
    if (IsChineseLang()) {
        br.HandleServerPacket("XP|2|42|2450|3500|117|0|+120% | \xE8\x8B\xA6\xE9\x9A\xBE 5", now, false);
        br.HandleServerPacket("KILL|15|Zombie|\xE7\x88\x86\xE5\xA4\xB4|12", now, false);
        br.HandleServerPacket("KILL|16|Houndeye|\xE4\xB8\x80\xE5\x87\xBB/\xE7\x88\x86\xE5\xA4\xB4|18", now, false);
        br.HandleServerPacket("STK|16|3|SAVAGE|4.50|5.00|240|2.20|0", now, false);
        br.HandleServerPacket("ACT|heal|+45 \xE6\xB2\xBB\xE7\x96\x97\xE9\x98\x9F\xE5\x8F\x8B", now, false);
        br.HandleServerPacket("ACT|bonus|+30 \xE7\x88\x86\xE5\xA4\xB4\xE5\xA5\x96\xE5\x8A\xB1", now, false);
        br.HandleServerPacket("BUFF|R:16:\xE9\x87\x8D\xE5\x8A\x9B;R:6:\xE6\x80\xA5\xE9\x80\x9F;D:28:\xE5\x8A\xA0\xE9\x80\x9F;R:24:\xE6\x8A\xA4\xE7\x9B\xBE", now, false);
    } else {
        br.HandleServerPacket("XP|2|42|2450|3500|117|0|+120% | HEROIC 5", now, false);
        br.HandleServerPacket("KILL|15|Zombie|HEADSHOT|12", now, false);
        br.HandleServerPacket("KILL|16|Houndeye|ONE-SHOT/HEADSHOT|18", now, false);
        br.HandleServerPacket("STK|16|3|SAVAGE|4.50|5.00|240|2.20|0", now, false);
        br.HandleServerPacket("ACT|heal|+45 ALLY HEAL", now, false);
        br.HandleServerPacket("ACT|bonus|+30 HEADSHOT BONUS", now, false);
        br.HandleServerPacket("BUFF|R:16:GRAV;R:6:HASTE;D:28:SPEED;R:24:SHIELD", now, false);
    }
    Log("Dispatched sample Division 2 XP + Killstreak + Combat Feed + Buff badges.\n");
}

void TriggerSampleLevelUp() {
    double now = GetHudState().elapsedTime;
    ServerBridge::Instance().HandleServerPacket(
        IsChineseLang()
            ? "XP|2|43|320|3600|480|1|+120% | \xE8\x8B\xA6\xE9\x9A\xBE 5"
            : "XP|2|43|320|3600|480|1|+120% | HEROIC 5",
        now, false);
    Log("Dispatched sample Division 2 SHD Level Up animation.\n");
}

void TriggerSampleHit() {
    double now = GetHudState().elapsedTime;
    auto& br = ServerBridge::Instance();
    if (IsChineseLang()) {
        br.HandleServerPacket("HIT|0|3|0|[\xE7\x8B\x82\xE6\x9A\xB4]|Alien Grunt|420|1200|145|", now, false);
        br.HandleServerPacket("HIT|1|3|0|[\xE9\x87\x8D\xE7\x94\xB2]|Heavy Bullsquid|680|950|62|", now, false);
        br.HandleServerPacket("HIT|2|3|1||Headcrab|0|120|120|\xE5\x87\xBB\xE6\x9D\x80\xE8\x80\x85: Agent", now, false);
    } else {
        br.HandleServerPacket("HIT|0|3|0|[FURY]|Alien Grunt|420|1200|145|", now, false);
        br.HandleServerPacket("HIT|1|3|0|[ARMORED]|Heavy Bullsquid|680|950|62|", now, false);
        br.HandleServerPacket("HIT|2|3|1||Headcrab|0|120|120|Killer: Agent", now, false);
    }
    Log("Dispatched 3 sample Division 2 HitFeedback target bars.\n");
}

void TriggerSampleWeaponSpec() {
    double now = GetHudState().elapsedTime;
    auto& br = ServerBridge::Instance();
    br.HandleServerPacket(
        "WPNSPEC|weapon_sniperrifle|SniperRifle|200|48|7|8192|2.10|0.85|2.00/0.10|0.05/0.00|3", now, false);
    br.HandleServerPacket(
        IsChineseLang()
            ? "WPNATT|\xE6\x88\x98\xE6\x9C\xAF\xE6\x8D\xA2\xE5\xBC\xB9;\xE9\xAB\x98\xE5\x80\x8D\xE7\x8B\x99\xE5\x87\xBB\xE9\x95\x9C;\xE9\x87\x8D\xE5\x9E\x8B\xE6\x9E\xAA\xE7\xAE\xA1"
            : "WPNATT|Tactical Mag;12x Sniper Scope;Heavy Barrel",
        now, false);
    br.HandleServerPacket("PANEL|Firemode|3|4.0|140,220,250|AUTO [E+R]", now, false);
    Log("Dispatched sample Division 2 Weapon Spec card.\n");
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
    TriggerSampleXp();
    TriggerSampleBoss();
    TriggerSampleHit();
    TriggerSampleWeaponSpec();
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
    SetCvarFloat("sdiv_chat_x", 1.8f);
    SetCvarFloat("sdiv_chat_y", 87.5f);
    SetCvarFloat("sdiv_chat_friend_colors", 1.0f);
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
    Log("Applied zero-collision default layout (Chat mid-left, 1P HUD shifted right, Pickup bottom-right).\n");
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
    SetCvarFloat("sdiv_hit_bar", 1.0f);
    SetCvarFloat("sdiv_hit_show_dead", 1.0f);
    SetCvarFloat("sdiv_hit_show_dmg", 1.0f);
    SetCvarFloat("sdiv_hit_pos", 2.0f);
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
    SetCvarFloat("sdiv_chat_friend_colors", 1.0f);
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
    SetCvarFloat("sdiv_hud_scale", 1.0f);
    SetCvarFloat("sdiv_minimap_x", 1.8f);
    SetCvarFloat("sdiv_minimap_y", 2.2f);
    SetCvarFloat("sdiv_minimap_scale", 1.0f);
    SetCvarFloat("sdiv_xp_x", 97.2f);
    SetCvarFloat("sdiv_xp_y", 2.2f);
    SetCvarFloat("sdiv_xp_scale", 1.0f);
    SetCvarFloat("sdiv_boss_x", 50.0f);
    SetCvarFloat("sdiv_boss_y", 2.4f);
    SetCvarFloat("sdiv_boss_scale", 1.0f);
    SetCvarFloat("sdiv_hit_x", 50.0f);
    SetCvarFloat("sdiv_hit_y", 63.0f);
    SetCvarFloat("sdiv_hit_scale", 1.0f);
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
    Log("Reset all SvenDivision settings to factory defaults.\n");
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
    g_cvars.protoVer = g_engfuncs.pfnRegisterVariable("sdiv_proto_ver", "1", FCVAR_CLIENTDLL);
    g_cvars.legacyMapIsac = g_engfuncs.pfnRegisterVariable("sdiv_legacy_map_isac", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.slots = g_engfuncs.pfnRegisterVariable("sdiv_slots", "hp,ap,fl,spd", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.blur = g_engfuncs.pfnRegisterVariable("sdiv_blur", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.glassAlpha = g_engfuncs.pfnRegisterVariable("sdiv_glass_alpha", "0.60", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.hitBar = g_engfuncs.pfnRegisterVariable("sdiv_hit_bar", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.hitShowDead = g_engfuncs.pfnRegisterVariable("sdiv_hit_show_dead", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.hitShowDmg = g_engfuncs.pfnRegisterVariable("sdiv_hit_show_dmg", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.hitPos = g_engfuncs.pfnRegisterVariable("sdiv_hit_pos", "2", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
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
    g_cvars.chatFriendColors = g_engfuncs.pfnRegisterVariable("sdiv_chat_friend_colors", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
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
    g_cvars.xpX = g_engfuncs.pfnRegisterVariable("sdiv_xp_x", "97.2", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.xpY = g_engfuncs.pfnRegisterVariable("sdiv_xp_y", "2.2", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.xpScale = g_engfuncs.pfnRegisterVariable("sdiv_xp_scale", "1.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.bossX = g_engfuncs.pfnRegisterVariable("sdiv_boss_x", "50.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.bossY = g_engfuncs.pfnRegisterVariable("sdiv_boss_y", "2.4", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.bossScale = g_engfuncs.pfnRegisterVariable("sdiv_boss_scale", "1.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.hitX = g_engfuncs.pfnRegisterVariable("sdiv_hit_x", "50.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.hitY = g_engfuncs.pfnRegisterVariable("sdiv_hit_y", "63.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
    g_cvars.hitScale = g_engfuncs.pfnRegisterVariable("sdiv_hit_scale", "1.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE);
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
    g_cvars.dumpHudText = g_engfuncs.pfnRegisterVariable("sdiv_dump_hudtext", "0", FCVAR_CLIENTDLL);
    g_cvars.debug = g_engfuncs.pfnRegisterVariable("sdiv_debug", "0", FCVAR_CLIENTDLL);

    g_engfuncs.pfnAddCommand("sdiv_menu", CmdMenu);
    g_engfuncs.pfnAddCommand("sdiv_toggle", CmdToggle);
    g_engfuncs.pfnAddCommand("sdiv_reload_ui", CmdReloadUi);
    g_engfuncs.pfnAddCommand("sdiv_version", CmdVersion);
    g_engfuncs.pfnAddCommand("sdiv_test_isac", CmdTestIsac);
    g_engfuncs.pfnAddCommand("sdiv_test_boss", CmdTestBoss);
    g_engfuncs.pfnAddCommand("sdiv_test_xp", CmdTestXp);
    g_engfuncs.pfnAddCommand("sdiv_test_levelup", CmdTestLevelUp);
    g_engfuncs.pfnAddCommand("sdiv_test_hit", CmdTestHit);
    g_engfuncs.pfnAddCommand("sdiv_test_hudbus", CmdTestHudBus);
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
    g_engfuncs.pfnAddCommand("sdiv_reset_layout", CmdResetLayout);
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
bool IsHitBarEnabled() { return IsPluginEnabled() && (!g_cvars.hitBar || g_cvars.hitBar->value != 0.0f); }
bool IsHitBarShowDeadEnabled() { return !g_cvars.hitShowDead || g_cvars.hitShowDead->value != 0.0f; }
bool IsHitBarShowDmgEnabled() { return !g_cvars.hitShowDmg || g_cvars.hitShowDmg->value != 0.0f; }
int GetHitFeedbackPosMode() { return std::clamp(g_cvars.hitPos ? static_cast<int>(g_cvars.hitPos->value) : 2, 0, 3); }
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
bool IsChatFriendColorsEnabled() { return !g_cvars.chatFriendColors || g_cvars.chatFriendColors->value != 0.0f; }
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
float GetMinimapXPercent() { return std::clamp(g_cvars.minimapX ? g_cvars.minimapX->value : 1.8f, 0.5f, 75.0f); }
float GetMinimapYPercent() { return std::clamp(g_cvars.minimapY ? g_cvars.minimapY->value : 2.2f, 0.5f, 75.0f); }
float GetMinimapScale() { return std::clamp((g_cvars.minimapScale ? g_cvars.minimapScale->value : 1.0f) * GetEffectiveOverlayScale(), 0.70f, 2.00f); }
float GetXpXPercent() { return std::clamp(g_cvars.xpX ? g_cvars.xpX->value : 97.2f, 22.0f, 99.0f); }
float GetXpYPercent() { return std::clamp(g_cvars.xpY ? g_cvars.xpY->value : 2.2f, 1.0f, 80.0f); }
float GetXpScale() { return std::clamp((g_cvars.xpScale ? g_cvars.xpScale->value : 1.0f) * GetEffectiveOverlayScale(), 0.65f, 2.05f); }
float GetBossXPercent() { return std::clamp(g_cvars.bossX ? g_cvars.bossX->value : 50.0f, 15.0f, 85.0f); }
float GetBossYPercent() { return std::clamp(g_cvars.bossY ? g_cvars.bossY->value : 2.4f, 1.0f, 80.0f); }
float GetBossScale() { return std::clamp((g_cvars.bossScale ? g_cvars.bossScale->value : 1.0f) * GetEffectiveOverlayScale(), 0.65f, 2.05f); }
float GetHitXPercent() { return std::clamp(g_cvars.hitX ? g_cvars.hitX->value : 50.0f, 10.0f, 90.0f); }
float GetHitYPercent() { return std::clamp(g_cvars.hitY ? g_cvars.hitY->value : 63.0f, 5.0f, 94.0f); }
float GetHitScale() { return std::clamp((g_cvars.hitScale ? g_cvars.hitScale->value : 1.0f) * GetEffectiveOverlayScale(), 0.65f, 2.05f); }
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
