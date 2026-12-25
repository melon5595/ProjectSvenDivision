#pragma once

#include <metahook.h>
#include <string>

namespace sdiv {

struct Cvars {
    cvar_t* enable = nullptr;
    cvar_t* lang = nullptr;
    cvar_t* vitals = nullptr;
    cvar_t* hideVanilla = nullptr;
    cvar_t* crosshairAmmo = nullptr;
    cvar_t* damageArc = nullptr;
    cvar_t* divisionCrosshair = nullptr;
    cvar_t* xhairStyle = nullptr;
    cvar_t* xhairColor = nullptr;
    cvar_t* xhairSize = nullptr;
    cvar_t* xhairThick = nullptr;
    cvar_t* xhairGap = nullptr;
    cvar_t* xhairDot = nullptr;
    cvar_t* xhairOutline = nullptr;
    cvar_t* xhairDynamic = nullptr;
    cvar_t* xhairAlpha = nullptr;
    cvar_t* arcPos = nullptr;
    cvar_t* arcColor = nullptr;
    cvar_t* arcRadius = nullptr;
    cvar_t* arcThick = nullptr;
    cvar_t* arcAlpha = nullptr;
    cvar_t* hitmarker = nullptr;
    cvar_t* hitmarkerStyle = nullptr;
    cvar_t* wpnSelector = nullptr;
    cvar_t* wpnCols = nullptr;
    cvar_t* wpnCard = nullptr;
    cvar_t* wpnSelX = nullptr;
    cvar_t* wpnSelY = nullptr;
    cvar_t* wpnSelScale = nullptr;
    cvar_t* pickup = nullptr;
    cvar_t* pickupX = nullptr;
    cvar_t* pickupY = nullptr;
    cvar_t* pickupScale = nullptr;
    cvar_t* hevStatus = nullptr;
    cvar_t* isac = nullptr;
    cvar_t* isacX = nullptr;
    cvar_t* isacY = nullptr;
    cvar_t* isacScale = nullptr;
    cvar_t* bridge = nullptr;
    cvar_t* protoVer = nullptr;
    cvar_t* legacyMapIsac = nullptr;
    cvar_t* slots = nullptr;
    cvar_t* blur = nullptr;
    cvar_t* glassAlpha = nullptr;
    cvar_t* squad2d = nullptr;
    cvar_t* squad3d = nullptr;
    cvar_t* squadMax = nullptr;
    cvar_t* tm3dWall = nullptr;
    cvar_t* tm3dDistMode = nullptr;
    cvar_t* tm3dBars = nullptr;
    cvar_t* tm3dDiamond = nullptr;
    cvar_t* tm3dStack = nullptr;
    cvar_t* tm3dMax = nullptr;
    cvar_t* tm3dRange = nullptr;
    cvar_t* tm3dScale = nullptr;
    cvar_t* tm3dAlpha = nullptr;
    cvar_t* tm3dHeight = nullptr;
    cvar_t* allyGlow = nullptr;
    cvar_t* allyGlowMode = nullptr;
    cvar_t* allyGlowColor = nullptr;
    cvar_t* allyGlowDist = nullptr;
    cvar_t* allyGlowThick = nullptr;
    cvar_t* allyGlowWallDist = nullptr;
    cvar_t* minimap = nullptr;
    cvar_t* minimapLidar = nullptr;
    cvar_t* minimapRange = nullptr;
    cvar_t* minimapLidarAlpha = nullptr;
    cvar_t* pvpRogue = nullptr;
    cvar_t* hideSpec = nullptr;
    cvar_t* notify = nullptr;
    cvar_t* notifyStyle = nullptr;
    cvar_t* centerPrint = nullptr;
    cvar_t* centerStyle = nullptr;
    cvar_t* textMenu = nullptr;
    cvar_t* menuStyle = nullptr;
    cvar_t* vote = nullptr;
    cvar_t* voteX = nullptr;
    cvar_t* voteY = nullptr;
    cvar_t* voteScale = nullptr;
    cvar_t* chat = nullptr;
    cvar_t* chatIdleStyle = nullptr;
    cvar_t* chatTime = nullptr;
    cvar_t* chatChan = nullptr;
    cvar_t* chatDiamond = nullptr;
    cvar_t* chatLines = nullptr;
    cvar_t* chatFade = nullptr;
    cvar_t* chatWidth = nullptr;
    cvar_t* chatFont = nullptr;
    cvar_t* chatAlpha = nullptr;
    cvar_t* chatScale = nullptr;
    cvar_t* chatX = nullptr;
    cvar_t* chatY = nullptr;
    cvar_t* scoreboard = nullptr;
    cvar_t* sbAvatar = nullptr;
    cvar_t* sbVitals = nullptr;
    cvar_t* sbLoss = nullptr;
    cvar_t* sbSteamId = nullptr;
    cvar_t* sbScale = nullptr;
    cvar_t* targetInfo = nullptr;
    cvar_t* targetPos = nullptr;
    cvar_t* targetStyle = nullptr;
    cvar_t* eccoCredits = nullptr;
    cvar_t* worldMobHp = nullptr;
    cvar_t* worldMobName = nullptr;
    cvar_t* worldMobHeight = nullptr;
    cvar_t* worldDmgNum = nullptr;
    cvar_t* dmgScale = nullptr;
    cvar_t* dmgMotion = nullptr;
    cvar_t* dmgCritScale = nullptr;
    cvar_t* overlayScale = nullptr;
    cvar_t* tiltStrength = nullptr;
    cvar_t* swayStrength = nullptr;
    cvar_t* glitchStrength = nullptr;
    cvar_t* hud1pX = nullptr;
    cvar_t* hud1pY = nullptr;
    cvar_t* hud3pX = nullptr;
    cvar_t* hud3pY = nullptr;
    cvar_t* hudScale = nullptr;
    cvar_t* minimapX = nullptr;
    cvar_t* minimapY = nullptr;
    cvar_t* minimapScale = nullptr;
    cvar_t* railX = nullptr;
    cvar_t* railY = nullptr;
    cvar_t* railScale = nullptr;
    cvar_t* squadX = nullptr;
    cvar_t* squadY = nullptr;
    cvar_t* squadScale = nullptr;
    cvar_t* wpnX = nullptr;
    cvar_t* wpnY = nullptr;
    cvar_t* wpnScale = nullptr;
    cvar_t* notifyX = nullptr;
    cvar_t* notifyY = nullptr;
    cvar_t* centerX = nullptr;
    cvar_t* centerY = nullptr;
    cvar_t* centerScale = nullptr;
    cvar_t* menuX = nullptr;
    cvar_t* menuY = nullptr;
    cvar_t* menuScale = nullptr;
    cvar_t* targetX = nullptr;
    cvar_t* targetY = nullptr;
    cvar_t* baseHp = nullptr;
    cvar_t* baseArmor = nullptr;
    cvar_t* grenadeWarn = nullptr;
    cvar_t* grenadeRange = nullptr;
    cvar_t* spdColor = nullptr;
    cvar_t* autoJump = nullptr;
    cvar_t* specHud = nullptr;
    cvar_t* vignette = nullptr;
    cvar_t* vignetteAlpha = nullptr;
    cvar_t* reviveRing = nullptr;
    cvar_t* lootBeams = nullptr;
    cvar_t* lootAmmo = nullptr;
    cvar_t* lootBadge = nullptr;
    cvar_t* lootWidth = nullptr;
    cvar_t* lootRange = nullptr;
    cvar_t* lootAlpha = nullptr;
    cvar_t* dumpHudText = nullptr;
    cvar_t* debug = nullptr;
};

Cvars& GetCvars();

void RegisterCvarsAndCommands();
void SetConsoleReady(bool ready);
void ResetLogFile();
void CloseLogFile();

void SetCvarFloat(const char* name, float val);
void SetCvarString(const char* name, const char* val);
void ResetAllCvarsToDefault();
void ResetLayoutCvarsToDefault();
bool SaveUserPreset(int slot);         // slot: 1..4 -> svencoop/svendivision/presets.ini
bool LoadUserPreset(int slot);
bool HasUserPreset(int slot);
std::string GetUserPresetName(int slot);
bool SetUserPresetName(int slot, const std::string& name);
void DispatchNativePreviewSamples();
void DispatchBridgePreviewSamples();
void DispatchAllPreviewSamples();
void TriggerSampleIsac();
void TriggerSampleWorldDmg();
void TriggerSampleNotify();
void TriggerSampleCenter();
void TriggerSampleTextMenu();
void TriggerSampleVote();
void TriggerSampleChat();
void TriggerSampleScoreboard();
void TriggerSamplePickup();
void TriggerSampleHevHazard();
void TriggerSampleArmorBreak();
void TriggerSampleGrenade();
void TriggerSampleWorldVfx();
void TriggerSampleWidget();

bool IsPluginEnabled();
int GetLangMode(); // 0=Auto (Windows UI lang), 1=zh_CN, 2=en_US
bool IsVitalsEnabled();
bool IsHideVanillaEnabled();
bool IsCrosshairAmmoEnabled();
bool IsDamageArcEnabled();
bool IsDivisionCrosshairEnabled();
int GetCrosshairStyle();
int GetCrosshairColor();
float GetCrosshairSize();
float GetCrosshairThick();
float GetCrosshairGap();
bool IsCrosshairDotEnabled();
bool IsCrosshairOutlineEnabled();
bool IsCrosshairDynamicEnabled();
float GetCrosshairAlpha();
int GetArcPos();
int GetArcColor();
float GetArcRadius();
float GetArcThick();
float GetArcAlpha();
bool IsHitmarkerEnabled();
int GetHitmarkerStyle();
bool IsWeaponSelectorEnabled();
int GetWeaponSelectorCols();
bool IsWeaponCardEnabled();
float GetWpnSelXPercent();
float GetWpnSelYPercent();
float GetWpnSelScale();
bool IsPickupFeedEnabled();
float GetPickupXPercent();
float GetPickupYPercent();
float GetPickupScale();
bool IsHevStatusEnabled();
bool IsIsacEnabled();
float GetIsacXPercent();
float GetIsacYPercent();
float GetIsacScale();
bool IsBridgeEnabled();
bool IsLegacyMapIsacEnabled();
bool IsBlurEnabled();
float GetGlassAlpha();
bool IsSquad2dEnabled();
bool IsSquad3dEnabled();
int GetSquadMaxCount();
int GetTm3dWallMode();     // 0=仅可见, 1=墙后紧凑标 (default), 2=全程完整
int GetTm3dDistMode();     // 0=仅墙后 (default), 1=始终显示, 2=不显示
bool IsTm3dBarsEnabled();
bool IsTm3dDiamondEnabled();
bool IsTm3dStackEnabled();
int GetTm3dMaxCount();     // 1..16 (default 8)
float GetTm3dRangeMeters();// 15..200 (>=199 means unlimited)
float GetTm3dScale();      // 0.70..1.50 (default 1.00)
float GetTm3dAlpha();      // 0.35..1.00 (default 0.95)
float GetTm3dHeightPx();   // -10..36 (default 6)
bool IsAllyGlowEnabled();
int GetAllyGlowMode();      // 0=仅墙后透视 (default), 1=全程透视, 2=仅可见描边
int GetAllyGlowColorMode(); // 0=小队区分色 (default), 1=友军青, 2=全境橙
float GetAllyGlowMaxDistMeters(); // 10..200 (>=199 means unlimited)
float GetAllyGlowThick();         // 4..32 (curstate.renderamt)
bool IsAllyGlowWallDistEnabled();
bool IsMinimapEnabled();
bool IsMinimapLidarEnabled();
int GetMinimapRangePreset(); // 0=25m, 1=40m, 2=60m
int GetMinimapRangeMeters();
float GetMinimapRangeUnits();
float GetMinimapLidarAlpha();
bool IsPvpRogueEnabled();
bool IsHideSpecEnabled();
bool IsNotifyEnabled();
int GetNotifyStyle();      // 0=Icon Classified (A, default), 1=Compact Tag Ticker (C)
bool IsCenterPrintEnabled();
int GetCenterPrintStyle(); // 0=Dual-Rule Sweep Banner (A), 1=Minimal Projection (C, default)
bool IsTextMenuEnabled();
int GetTextMenuStyle();    // 0=2D List, 1=3D Floating Display (default)
bool IsVoteEnabled();
float GetVoteXPercent();
float GetVoteYPercent();
float GetVoteScale();
bool IsChatEnabled();
int GetChatIdleStyle();    // 0=无框透明 (图2, 默认), 1=常驻微磨砂
int GetChatTimeMode();     // 0=关闭, 1=仅展开时 (默认), 2=始终显示
bool IsChatChanEnabled();
bool IsChatDiamondEnabled();
int GetChatMaxLines();     // 4..12 (default 7)
float GetChatFadeSec();    // 5..30 (>=29.5 means stay forever)
float GetChatWidthDp();    // 340..580 (default 440)
float GetChatFontDp();     // 13..19 (default 15)
float GetChatAlpha();      // 0.25..0.90 (default 0.62)
float GetChatScale();      // 0.75..1.40 * effectiveOverlay
float GetChatXPercent();
float GetChatYPercent();
bool IsScoreboardEnabled();
bool IsScoreboardAvatarEnabled();
bool IsScoreboardVitalsEnabled();
bool IsScoreboardLossEnabled();
int GetScoreboardSteamIdMode(); // 0=Off, 1=STEAM_0:X:Y (default), 2=SteamID64
float GetScoreboardScale();
int GetTargetInfoMode();   // 0=vanilla, 1=Division 2 scanner card, 2=hidden
int GetTargetInfoPos();    // 0=Above Main HUD (default), 1=Left of Main HUD, 2=Right of Main HUD, 3=Top-Left Minimap Rail
int GetTargetInfoStyle();  // 0=战术档案 (default), 1=镜像副翼
bool IsEccoCreditsEnabled();
bool IsWorldMobHpEnabled();
bool IsWorldMobNameEnabled();
float GetWorldMobHeightPx(); // -10..40 (default 10)
bool IsWorldDmgNumEnabled();
float GetDmgNumScale();
int GetDmgNumMotion();
float GetDmgCritScale();
float GetOverlayScale();
float GetEffectiveOverlayScale(); // Built-in +20% default baseline for all non-main-HUD overlays
bool IsDumpHudTextEnabled();
bool IsDebugEnabled();
const char* GetSlotsConfig();
float GetTiltStrength();
float GetSwayStrength();
float GetGlitchStrength();
float GetHud1pXPercent();
float GetHud1pYPercent();
float GetHud3pXPercent();
float GetHud3pYPercent();
float GetHudScale();
float GetMinimapXPercent();
float GetMinimapYPercent();
float GetMinimapScale();
bool IsRailAutoX();
float GetRailXPercent();
float GetRailYPercent();
float GetRailScale();
float GetSquadXPercent();
float GetSquadYPercent();
float GetSquadScale();
float GetWpnXPercent();
float GetWpnYPercent();
float GetWpnScale();
float GetNotifyXPercent();
float GetNotifyYPercent();
float GetCenterXPercent();
float GetCenterYPercent();
float GetCenterScale();
float GetTextMenuXPercent();
float GetTextMenuYPercent();
float GetTextMenuScale();
float GetTargetInfoXPercent();
float GetTargetInfoYPercent();
int GetBaseMaxHealth();
int GetBaseMaxArmor();
bool IsGrenadeWarnEnabled();
float GetGrenadeWarnRangeMeters(); // 4..25 m (default 10)
bool IsSpdColorEnabled();
bool IsAutoJumpEnabled();          // default OFF (0)
bool IsSpecHudEnabled();
bool IsVignetteEnabled();
float GetVignetteAlpha();          // 0.15..1.00 (default 0.55)
bool IsReviveRingEnabled();
bool IsLootBeamsEnabled();
bool IsLootAmmoEnabled();
bool IsLootBadgeEnabled();
float GetLootBeamWidth();          // 0.65..1.60 (default 1.15)
float GetLootBeamRangeMeters();    // 8..45 m (default 22)
float GetLootBeamAlpha();          // 0.25..1.00 (default 0.85)

void Log(const char* fmt, ...);
void DebugLog(const char* fmt, ...);

} // namespace sdiv
