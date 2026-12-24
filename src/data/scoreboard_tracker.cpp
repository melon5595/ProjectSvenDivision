#include "data/scoreboard_tracker.h"
#include "core/cvars.h"
#include "core/plugin.h"
#include "data/usermsg_hook.h"

#include <Windows.h>
#include <cl_entity.h>
#include <com_model.h>
#include <r_studioint.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace sdiv {

namespace {

using CmdFunc = void (*)();
CmdFunc g_origShowScores = nullptr;
CmdFunc g_origHideScores = nullptr;

// Flat C API function pointers dynamically resolved from steam_api.dll (no static link dependency)
using FnGetHSteamUser = int(__cdecl*)();
using FnFindOrCreateUserInterface = void*(__cdecl*)(int hSteamUser, const char* pszVersion);
using FnUserGetSteamID = uint64_t(__cdecl*)(void* self);
using FnFriendsRequestUserInfo = bool(__cdecl*)(void* self, uint64_t steamId, bool bRequireNameOnly);
using FnFriendsGetPersonaName = const char*(__cdecl*)(void* self, uint64_t steamId);
using FnFriendsGetAvatar = int(__cdecl*)(void* self, uint64_t steamId);
using FnFriendsGetRelationship = int(__cdecl*)(void* self, uint64_t steamId);
using FnFriendsHasFriend = bool(__cdecl*)(void* self, uint64_t steamId, int iFriendFlags);
using FnFriendsActivateOverlay = void(__cdecl*)(void* self, const char* pchDialog, uint64_t steamId);
using FnUtilsGetImageSize = bool(__cdecl*)(void* self, int iImage, uint32_t* pnWidth, uint32_t* pnHeight);
using FnUtilsGetImageRGBA = bool(__cdecl*)(void* self, int iImage, uint8_t* pubDest, int nDestBufferSize);

struct SteamFlatFuncs {
    FnUserGetSteamID userGetSteamID = nullptr;
    FnFriendsRequestUserInfo reqUserInfo = nullptr;
    FnFriendsGetPersonaName getPersonaName = nullptr;
    FnFriendsGetAvatar getMediumAvatar = nullptr;
    FnFriendsGetAvatar getSmallAvatar = nullptr;
    FnFriendsGetRelationship getFriendRelationship = nullptr;
    FnFriendsHasFriend hasFriend = nullptr;
    FnFriendsActivateOverlay activateOverlay = nullptr;
    FnUtilsGetImageSize getImageSize = nullptr;
    FnUtilsGetImageRGBA getImageRGBA = nullptr;
};

SteamFlatFuncs g_steamFlat{};

void Cmd_HookShowScores() {
    if (IsScoreboardEnabled()) {
        ScoreboardTracker::Instance().SetHeld(true);
        return;
    }
    if (g_origShowScores) {
        g_origShowScores();
    }
}

void Cmd_HookHideScores() {
    ScoreboardTracker::Instance().SetHeld(false);
    if (IsScoreboardEnabled()) {
        return;
    }
    if (g_origHideScores) {
        g_origHideScores();
    }
}

std::string CleanMapBaseName(const char* rawLevel) {
    if (!rawLevel || !rawLevel[0]) return "";
    std::string s = rawLevel;
    size_t slash = s.find_last_of("/\\");
    if (slash != std::string::npos) s = s.substr(slash + 1);
    size_t dot = s.rfind('.');
    if (dot != std::string::npos) s = s.substr(0, dot);
    return s;
}

} // namespace

ScoreboardTracker& ScoreboardTracker::Instance() {
    static ScoreboardTracker inst;
    return inst;
}

void ScoreboardTracker::InstallHooks() {
    if (hooksInstalled_ || !g_pMetaHookAPI || !g_pMetaHookAPI->HookCmd) {
        return;
    }
    g_origShowScores = g_pMetaHookAPI->HookCmd("+showscores", Cmd_HookShowScores);
    g_origHideScores = g_pMetaHookAPI->HookCmd("-showscores", Cmd_HookHideScores);
    hooksInstalled_ = true;
    Log("Scoreboard +showscores/-showscores command hooks installed.\n");
}

void ScoreboardTracker::Shutdown() {
    if (hooksInstalled_ && g_pMetaHookAPI && g_pMetaHookAPI->HookCmd) {
        if (g_origShowScores) g_pMetaHookAPI->HookCmd("+showscores", g_origShowScores);
        if (g_origHideScores) g_pMetaHookAPI->HookCmd("-showscores", g_origHideScores);
    }
    g_origShowScores = nullptr;
    g_origHideScores = nullptr;
    hooksInstalled_ = false;
    ClearGlTextures();
    steamChecked_ = false;
    steamUser_ = nullptr;
    steamFriends_ = nullptr;
    steamUtils_ = nullptr;
    g_steamFlat = {};
    CloseAll();
}

void ScoreboardTracker::ResetForNewMap() {
    for (int i = 0; i <= 32; ++i) {
        slots_[i] = SlotRecord{};
    }
    nextMap_.clear();
    ackedBanMask_ = 0;
    serverVoiceModEnable_ = -1;
    lastVoiceSyncAt_ = -100.0;
    intermission_ = false;
    CloseAll();
}

void ScoreboardTracker::SetEngineStudioApi(engine_studio_api_s* api) {
    studioApi_ = api;
}

void ScoreboardTracker::OnScoreInfo(int clientIndex, float frags, int deaths, int hp, int ap,
                                    int team, bool hpHidden, bool apHidden, bool showExtras, int adminLevel) {
    if (clientIndex < 1 || clientIndex > 32) return;
    auto& s = slots_[clientIndex];
    s.scoreValid = true;
    s.frags = std::isfinite(frags) ? static_cast<int>(std::lround(frags)) : 0;
    s.deaths = deaths;
    s.hp = hp;
    s.ap = ap;
    s.team = team;
    s.hpHidden = hpHidden;
    s.apHidden = apHidden;
    s.showExtras = showExtras;
    s.adminLevel = adminLevel;
}

void ScoreboardTracker::OnServerName(const std::string& name) {
    serverName_ = name;
}

void ScoreboardTracker::OnNextMap(const std::string& nextMap) {
    nextMap_ = nextMap;
}

void ScoreboardTracker::OnSpectator(int clientIndex, bool isSpec) {
    if (clientIndex < 1 || clientIndex > 32) return;
    slots_[clientIndex].spectatorMsg = isSpec;
}

void ScoreboardTracker::OnPlayerDisconnect(int clientIndex) {
    if (clientIndex < 1 || clientIndex > 32) return;
    slots_[clientIndex] = SlotRecord{};
}

void ScoreboardTracker::OnVoiceMask(uint32_t serverBannedMask, int modEnable) {
    ackedBanMask_ = serverBannedMask;
    serverVoiceModEnable_ = modEnable;
}

void ScoreboardTracker::OnReqVoiceState() {
    SyncVoiceBanToServer(true);
}

void ScoreboardTracker::SetHeld(bool held) {
    if (held) {
        if (pinned_) {
            // Pressing Tab again while pinned cleanly dismisses pinned pointer scoreboard
            CloseAll();
            return;
        }
        held_ = true;
    } else {
        held_ = false;
        if (!pinned_ && !intermission_ && !previewActive_) {
            pointerMode_ = false;
            scrollRows_ = 0;
        }
    }
}

void ScoreboardTracker::SetIntermission(bool intermission) {
    if (intermission == intermission_) return;
    intermission_ = intermission;
    if (!intermission && !held_ && !pinned_) {
        pointerMode_ = false;
    }
}

bool ScoreboardTracker::IsVisible() const {
    if (!IsScoreboardEnabled()) return false;
    return held_ || pinned_ || intermission_ || previewActive_;
}

void ScoreboardTracker::SetPointerMode(bool enabled) {
    if (enabled && IsVisible()) {
        pointerMode_ = true;
        pinned_ = true; // Stay open cleanly when player releases Tab to interact with mouse
    } else {
        pointerMode_ = false;
        pinned_ = false;
        if (!held_) {
            scrollRows_ = 0;
        }
    }
}

void ScoreboardTracker::CloseAll() {
    held_ = false;
    pinned_ = false;
    pointerMode_ = false;
    previewActive_ = false;
    previewExpireAt_ = -100.0;
    scrollRows_ = 0;
}

void ScoreboardTracker::TogglePreview(double now) {
    if (previewActive_) {
        CloseAll();
    } else {
        previewActive_ = true;
        previewExpireAt_ = now + 8.0;
        scrollRows_ = 0;
    }
}

bool ScoreboardTracker::EnsureSteamBound() {
    if (steamUser_ && steamFriends_ && steamUtils_) {
        return true;
    }
    HMODULE hSteam = GetModuleHandleA("steam_api.dll");
    if (!hSteam) return false;

    auto fnGetUser = reinterpret_cast<FnGetHSteamUser>(GetProcAddress(hSteam, "SteamAPI_GetHSteamUser"));
    auto fnFindIface = reinterpret_cast<FnFindOrCreateUserInterface>(
        GetProcAddress(hSteam, "SteamInternal_FindOrCreateUserInterface"));
    if (!fnGetUser || !fnFindIface) return false;

    int hUser = fnGetUser();
    if (hUser == 0) return false;

    if (!steamUser_) {
        const char* vers[] = {"SteamUser020", "SteamUser021", "SteamUser023", "SteamUser019"};
        for (const char* v : vers) {
            if (void* p = fnFindIface(hUser, v)) { steamUser_ = p; break; }
        }
    }
    if (!steamFriends_) {
        const char* vers[] = {"SteamFriends017", "SteamFriends018", "SteamFriends015"};
        for (const char* v : vers) {
            if (void* p = fnFindIface(hUser, v)) { steamFriends_ = p; break; }
        }
    }
    if (!steamUtils_) {
        const char* vers[] = {"SteamUtils009", "SteamUtils010", "SteamUtils008"};
        for (const char* v : vers) {
            if (void* p = fnFindIface(hUser, v)) { steamUtils_ = p; break; }
        }
    }

    if (!steamChecked_) {
        steamChecked_ = true;
        g_steamFlat.userGetSteamID = reinterpret_cast<FnUserGetSteamID>(GetProcAddress(hSteam, "SteamAPI_ISteamUser_GetSteamID"));
        g_steamFlat.reqUserInfo = reinterpret_cast<FnFriendsRequestUserInfo>(GetProcAddress(hSteam, "SteamAPI_ISteamFriends_RequestUserInformation"));
        g_steamFlat.getPersonaName = reinterpret_cast<FnFriendsGetPersonaName>(GetProcAddress(hSteam, "SteamAPI_ISteamFriends_GetFriendPersonaName"));
        g_steamFlat.getMediumAvatar = reinterpret_cast<FnFriendsGetAvatar>(GetProcAddress(hSteam, "SteamAPI_ISteamFriends_GetMediumFriendAvatar"));
        g_steamFlat.getSmallAvatar = reinterpret_cast<FnFriendsGetAvatar>(GetProcAddress(hSteam, "SteamAPI_ISteamFriends_GetSmallFriendAvatar"));
        g_steamFlat.getFriendRelationship = reinterpret_cast<FnFriendsGetRelationship>(GetProcAddress(hSteam, "SteamAPI_ISteamFriends_GetFriendRelationship"));
        g_steamFlat.hasFriend = reinterpret_cast<FnFriendsHasFriend>(GetProcAddress(hSteam, "SteamAPI_ISteamFriends_HasFriend"));
        g_steamFlat.activateOverlay = reinterpret_cast<FnFriendsActivateOverlay>(GetProcAddress(hSteam, "SteamAPI_ISteamFriends_ActivateGameOverlayToUser"));
        g_steamFlat.getImageSize = reinterpret_cast<FnUtilsGetImageSize>(GetProcAddress(hSteam, "SteamAPI_ISteamUtils_GetImageSize"));
        g_steamFlat.getImageRGBA = reinterpret_cast<FnUtilsGetImageRGBA>(GetProcAddress(hSteam, "SteamAPI_ISteamUtils_GetImageRGBA"));
        Log("Dynamic steam_api.dll binding: User=%p Friends=%p Utils=%p\n", steamUser_, steamFriends_, steamUtils_);
    }
    return (steamUser_ != nullptr && steamFriends_ != nullptr && steamUtils_ != nullptr);
}

uint64_t ScoreboardTracker::QueryLocalSteamId() {
    if (!EnsureSteamBound() || !steamUser_ || !g_steamFlat.userGetSteamID) return 0;
    return g_steamFlat.userGetSteamID(steamUser_);
}

bool ScoreboardTracker::IsSteamFriend(uint64_t steamId64) {
    if (!steamId64 || !EnsureSteamBound() || !steamFriends_) return false;
    if (g_steamFlat.getFriendRelationship) {
        // k_EFriendRelationshipFriend == 3
        return g_steamFlat.getFriendRelationship(steamFriends_, steamId64) == 3;
    }
    if (g_steamFlat.hasFriend) {
        // k_EFriendFlagImmediate == 0x04
        return g_steamFlat.hasFriend(steamFriends_, steamId64, 0x04);
    }
    return false;
}

std::string ScoreboardTracker::QuerySteamPersona(uint64_t steamId64) {
    if (!steamId64 || !EnsureSteamBound() || !steamFriends_) return "";
    if (g_steamFlat.reqUserInfo && g_steamFlat.reqUserInfo(steamFriends_, steamId64, true)) {
        return ""; // Steam is still fetching persona info asynchronously
    }
    if (!g_steamFlat.getPersonaName) return "";
    const char* p = g_steamFlat.getPersonaName(steamFriends_, steamId64);
    if (!p || !p[0] || std::strcmp(p, "[unknown]") == 0 || std::strcmp(p, "unknown") == 0) {
        return "";
    }
    return std::string(p);
}

void ScoreboardTracker::PollSteamAvatar(uint64_t steamId64, double now, const gl::Api& gl) {
    if (!steamId64 || !EnsureSteamBound() || !steamFriends_ || !steamUtils_) return;
    if (!g_steamFlat.getImageSize || !g_steamFlat.getImageRGBA) return;
    if (!avatarCache_.count(steamId64) && avatarCache_.size() >= 128) return;

    AvatarTexEntry& entry = avatarCache_[steamId64];
    if (entry.noAvatar || entry.texId != 0 || now < entry.nextPollAt) {
        return;
    }
    entry.nextPollAt = now + 0.35;

    if (g_steamFlat.reqUserInfo && g_steamFlat.reqUserInfo(steamFriends_, steamId64, false)) {
        return; // Requested avatar download from Steam servers; retry next poll
    }

    int handle = 0;
    if (g_steamFlat.getMediumAvatar) {
        handle = g_steamFlat.getMediumAvatar(steamFriends_, steamId64);
    }
    if (handle == 0 && g_steamFlat.getSmallAvatar) {
        handle = g_steamFlat.getSmallAvatar(steamFriends_, steamId64);
    }
    if (handle == 0) {
        entry.noAvatar = true;
        return;
    }
    if (handle < 0) {
        if (g_steamFlat.reqUserInfo) g_steamFlat.reqUserInfo(steamFriends_, steamId64, false);
        return; // Pending async download
    }

    uint32_t w = 0, h = 0;
    if (!g_steamFlat.getImageSize(steamUtils_, handle, &w, &h) || w == 0 || h == 0 || w > 256 || h > 256) {
        return;
    }
    std::vector<uint8_t> rgba(static_cast<size_t>(w) * h * 4);
    if (!g_steamFlat.getImageRGBA(steamUtils_, handle, rgba.data(), static_cast<int>(rgba.size()))) {
        return;
    }

    // Premultiply alpha for RmlUi's GL_ONE / GL_ONE_MINUS_SRC_ALPHA blend state
    for (size_t i = 0; i < rgba.size(); i += 4) {
        unsigned int a = rgba[i + 3];
        if (a < 255) {
            rgba[i] = static_cast<uint8_t>((static_cast<unsigned int>(rgba[i]) * a) / 255u);
            rgba[i + 1] = static_cast<uint8_t>((static_cast<unsigned int>(rgba[i + 1]) * a) / 255u);
            rgba[i + 2] = static_cast<uint8_t>((static_cast<unsigned int>(rgba[i + 2]) * a) / 255u);
        }
    }

    GLuint texId = 0;
    glGenTextures(1, &texId);
    if (!texId) return;
    glBindTexture(GL_TEXTURE_2D, texId);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    constexpr GLint kGlClampToEdge = 0x812F;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, kGlClampToEdge);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, kGlClampToEdge);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(w), static_cast<GLsizei>(h),
                 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    glBindTexture(GL_TEXTURE_2D, 0);

    entry.steamImgHandle = handle;
    entry.texId = texId;
    (void)gl;
}

GLuint ScoreboardTracker::GetAvatarTexture(uint64_t steamId64) const {
    auto it = avatarCache_.find(steamId64);
    return (it != avatarCache_.end()) ? it->second.texId : 0;
}

void ScoreboardTracker::ClearGlTextures() {
    if (wglGetCurrentContext()) {
        for (auto& kv : avatarCache_) {
            if (kv.second.texId) {
                GLuint id = kv.second.texId;
                glDeleteTextures(1, &id);
                kv.second.texId = 0;
            }
        }
    }
    avatarCache_.clear();
}

void ScoreboardTracker::Update(double now, const gl::Api* gl) {
    if (previewActive_ && now >= previewExpireAt_ && !pointerMode_) {
        previewActive_ = false;
    }

    // Periodic voice ban sync (once per second when muted players exist)
    if (!mutedSteamIds_.empty() && (now - lastVoiceSyncAt_) >= 1.0) {
        SyncVoiceBanToServer(false);
        lastVoiceSyncAt_ = now;
    }

    if (!IsVisible()) {
        return;
    }

    const cl_entity_t* local = g_engfuncs.GetLocalPlayer ? g_engfuncs.GetLocalPlayer() : nullptr;
    const int localIdx = local ? local->index : -1;
    const bool wantAvatars = IsScoreboardAvatarEnabled() && (gl != nullptr);

    for (int i = 1; i <= 32; ++i) {
        uint64_t sid = 0;
        bool connected = false;
        if (studioApi_ && studioApi_->PlayerInfo) {
            const auto* pi = reinterpret_cast<const player_info_sc_t*>(studioApi_->PlayerInfo(i - 1));
            if (pi && pi->name[0]) {
                connected = true;
                sid = pi->m_nSteamID;
            }
        }
        if (!connected && g_engfuncs.pfnGetPlayerInfo) {
            hud_player_info_t hpi{};
            g_engfuncs.pfnGetPlayerInfo(i, &hpi);
            if (hpi.name && hpi.name[0]) {
                connected = true;
            }
        }
        if (!connected) continue;

        auto& rec = slots_[i];
        if (i == localIdx) {
            uint64_t localSid = QueryLocalSteamId();
            if (localSid != 0) sid = localSid;
        }
        if (sid != rec.cachedSteamId64) {
            rec.cachedSteamId64 = sid;
            rec.cachedPersona.clear();
            rec.lastPersonaTryAt = -100.0;
        }
        if (sid != 0 && rec.cachedPersona.empty() && (now - rec.lastPersonaTryAt) >= 1.0) {
            rec.lastPersonaTryAt = now;
            rec.cachedPersona = QuerySteamPersona(sid);
        }
        if (wantAvatars && sid != 0) {
            PollSteamAvatar(sid, now, *gl);
        }
    }
}

uint64_t ScoreboardTracker::GetPlayerSteamId64(int clientIndex) const {
    if (clientIndex < 1 || clientIndex > 32) return 0;
    if (slots_[clientIndex].cachedSteamId64 != 0) {
        return slots_[clientIndex].cachedSteamId64;
    }
    if (studioApi_ && studioApi_->PlayerInfo) {
        const auto* pi = reinterpret_cast<const player_info_sc_t*>(studioApi_->PlayerInfo(clientIndex - 1));
        if (pi && pi->name[0] && pi->m_nSteamID != 0) {
            return pi->m_nSteamID;
        }
    }
    const cl_entity_t* local = g_engfuncs.GetLocalPlayer ? g_engfuncs.GetLocalPlayer() : nullptr;
    if (local && local->index == clientIndex) {
        return const_cast<ScoreboardTracker*>(this)->QueryLocalSteamId();
    }
    return 0;
}

ScoreboardSnapshot ScoreboardTracker::BuildSnapshot() const {
    ScoreboardSnapshot snap{};
    snap.visible = IsVisible();
    snap.pointerMode = IsPointerMode();
    snap.intermission = intermission_;
    snap.serverName = serverName_.empty() ? "Sven Co-op Server" : serverName_;
    snap.mapName = g_engfuncs.pfnGetLevelName ? CleanMapBaseName(g_engfuncs.pfnGetLevelName()) : "";
    snap.nextMap = nextMap_;
    snap.maxPlayers = (g_engfuncs.GetMaxClients && g_engfuncs.GetMaxClients() > 0) ? g_engfuncs.GetMaxClients() : 32;
    snap.localPing = GetHudState().pingMs;
    snap.localLoss = GetHudState().packetLoss;

    const cl_entity_t* local = g_engfuncs.GetLocalPlayer ? g_engfuncs.GetLocalPlayer() : nullptr;
    const int localIdx = local ? local->index : -1;

    int pingSum = 0;
    int pingCount = 0;
    int pvpTeamCount = 0;

    for (int i = 1; i <= 32; ++i) {
        const player_info_sc_t* pi = (studioApi_ && studioApi_->PlayerInfo)
                                         ? reinterpret_cast<const player_info_sc_t*>(studioApi_->PlayerInfo(i - 1))
                                         : nullptr;
        hud_player_info_t hpi{};
        if (g_engfuncs.pfnGetPlayerInfo) {
            g_engfuncs.pfnGetPlayerInfo(i, &hpi);
        }
        const char* rawName = (pi && pi->name[0]) ? pi->name : ((hpi.name && hpi.name[0]) ? hpi.name : nullptr);
        if (!rawName || !rawName[0]) continue;

        const auto& rec = slots_[i];
        ScoreboardPlayer p{};
        p.index = i;
        p.connected = true;
        p.isSelf = (i == localIdx) || (hpi.thisplayer != 0);
        p.name = rawName;
        p.ping = (hpi.ping > 0) ? static_cast<int>(hpi.ping) : (pi ? pi->ping : 0);
        p.loss = (hpi.packetloss > 0) ? static_cast<int>(hpi.packetloss) : (pi ? pi->packet_loss : 0);
        p.isSpectator = rec.spectatorMsg || (pi && pi->spectator != 0) || (hpi.spectator != 0);

        p.steamId64 = rec.cachedSteamId64 ? rec.cachedSteamId64 : (pi ? pi->m_nSteamID : 0);
        p.isBot = (!p.isSelf && p.steamId64 == 0 && p.ping == 0);
        p.steamPersona = rec.cachedPersona;
        if (p.steamId64 != 0) {
            p.steamId2 = FormatSteamId2(p.steamId64);
            p.steamId64Str = std::to_string(p.steamId64);
            p.hasAvatarTex = (GetAvatarTexture(p.steamId64) != 0);
            if (!p.isSelf) {
                p.isSteamFriend = const_cast<ScoreboardTracker*>(this)->IsSteamFriend(p.steamId64);
            }
        } else {
            p.steamId2 = p.isBot ? "BOT" : "UNKNOWN";
        }

        if (rec.scoreValid) {
            p.frags = rec.frags;
            p.deaths = rec.deaths;
            p.health = rec.hp;
            p.armor = rec.ap;
            p.team = rec.team;
            p.hpHidden = rec.hpHidden;
            p.apHidden = rec.apHidden;
            p.showExtras = rec.showExtras;
            p.adminLevel = rec.adminLevel;
        }
        if (p.isSelf) {
            const auto& hs = GetHudState();
            p.health = hs.health;
            p.armor = hs.armor;
            p.hpHidden = false;
            p.apHidden = false;
            if (p.ping <= 0 && hs.pingMs > 0) p.ping = hs.pingMs;
            if (p.loss <= 0 && hs.packetLoss > 0) p.loss = hs.packetLoss;
        }
        p.isDead = !p.isSpectator && !p.hpHidden && (p.health <= 0);
        p.isMuted = (p.steamId64 != 0) && IsSteamIdMuted(p.steamId64);

        if (p.team >= 16 && p.team <= 19) {
            ++pvpTeamCount;
        }
        if (!p.isBot && p.ping > 0) {
            pingSum += p.ping;
            ++pingCount;
        }
        snap.players.push_back(std::move(p));
    }

    snap.totalOnline = static_cast<int>(snap.players.size());
    snap.avgPing = (pingCount > 0) ? (pingSum / pingCount) : snap.localPing;
    snap.isTeamPvp = (pvpTeamCount > 0);
    return snap;
}

std::string ScoreboardTracker::FormatSteamId2(uint64_t steamId64) {
    if (steamId64 < 76561197960265728ULL) {
        return "UNKNOWN";
    }
    uint64_t accountId = steamId64 - 76561197960265728ULL;
    uint64_t y = accountId & 1ULL;
    uint64_t z = accountId >> 1ULL;
    char buf[48];
    std::snprintf(buf, sizeof(buf), "STEAM_0:%llu:%llu",
                  static_cast<unsigned long long>(y), static_cast<unsigned long long>(z));
    return std::string(buf);
}

bool ScoreboardTracker::OpenSteamProfile(uint64_t steamId64) {
    if (!steamId64 || !EnsureSteamBound() || !steamFriends_ || !g_steamFlat.activateOverlay) {
        return false;
    }
    g_steamFlat.activateOverlay(steamFriends_, "steamid", steamId64);
    return true;
}

bool ScoreboardTracker::CopyToClipboardUtf8(const std::string& text) const {
    if (text.empty()) return false;
    int wlen = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    if (wlen <= 0) return false;
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, static_cast<size_t>(wlen) * sizeof(wchar_t));
    if (!hMem) return false;
    wchar_t* dst = static_cast<wchar_t*>(GlobalLock(hMem));
    if (!dst) {
        GlobalFree(hMem);
        return false;
    }
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, dst, wlen);
    GlobalUnlock(hMem);

    if (!OpenClipboard(nullptr)) {
        GlobalFree(hMem);
        return false;
    }
    EmptyClipboard();
    if (!SetClipboardData(CF_UNICODETEXT, hMem)) {
        CloseClipboard();
        GlobalFree(hMem);
        return false;
    }
    CloseClipboard();
    return true;
}

bool ScoreboardTracker::ToggleMutePlayer(int clientIndex) {
    if (clientIndex < 1 || clientIndex > 32) return false;
    const cl_entity_t* local = g_engfuncs.GetLocalPlayer ? g_engfuncs.GetLocalPlayer() : nullptr;
    if (local && local->index == clientIndex) return false;

    uint64_t sid = slots_[clientIndex].cachedSteamId64;
    if (sid == 0 && studioApi_ && studioApi_->PlayerInfo) {
        if (const auto* pi = reinterpret_cast<const player_info_sc_t*>(studioApi_->PlayerInfo(clientIndex - 1))) {
            sid = pi->m_nSteamID;
        }
    }
    if (sid == 0) return false;

    bool nowMuted = false;
    if (mutedSteamIds_.count(sid)) {
        mutedSteamIds_.erase(sid);
        nowMuted = false;
    } else {
        mutedSteamIds_.insert(sid);
        nowMuted = true;
    }
    SyncVoiceBanToServer(true);
    return nowMuted;
}

bool ScoreboardTracker::IsPlayerMuted(int clientIndex) const {
    if (clientIndex < 1 || clientIndex > 32) return false;
    return IsSteamIdMuted(slots_[clientIndex].cachedSteamId64);
}

bool ScoreboardTracker::IsSteamIdMuted(uint64_t steamId64) const {
    return steamId64 != 0 && mutedSteamIds_.count(steamId64) != 0;
}

void ScoreboardTracker::SyncVoiceBanToServer(bool force) {
    if (!g_engfuncs.pfnServerCmd || !g_engfuncs.pfnGetLevelName) return;
    const char* lvl = g_engfuncs.pfnGetLevelName();
    if (!lvl || !lvl[0]) return;

    uint32_t banMask = 0;
    for (int i = 1; i <= 32; ++i) {
        uint64_t sid = slots_[i].cachedSteamId64;
        if (sid != 0 && mutedSteamIds_.count(sid)) {
            banMask |= (1u << (i - 1));
        }
    }
    if (!force && banMask == ackedBanMask_) return;

    char cmd[64];
    std::snprintf(cmd, sizeof(cmd), "vban %x\n", banMask);
    g_engfuncs.pfnServerCmd(cmd);
}

void ScoreboardTracker::IssueVoteKick(int clientIndex) {
    if (clientIndex < 1 || clientIndex > 32 || !g_engfuncs.pfnClientCmd) return;
    const auto* pi = (studioApi_ && studioApi_->PlayerInfo)
                         ? reinterpret_cast<const player_info_sc_t*>(studioApi_->PlayerInfo(clientIndex - 1))
                         : nullptr;
    if (pi && pi->name[0]) {
        std::string safeName = pi->name;
        for (char& c : safeName) {
            if (c == '"' || c == ';' || c == '\n' || c == '\r') c = ' ';
        }
        std::string cmd = "votekick \"" + safeName + "\"\n";
        g_engfuncs.pfnClientCmd(cmd.c_str());
    }
}

void ScoreboardTracker::ShowToast(const std::string& msg, double now) {
    toastText_ = msg;
    toastExpireAt_ = now + 2.4;
}

void ScoreboardTracker::ScrollRows(int deltaRows) {
    scrollRows_ = std::clamp(scrollRows_ + deltaRows, 0, 26);
}

} // namespace sdiv
