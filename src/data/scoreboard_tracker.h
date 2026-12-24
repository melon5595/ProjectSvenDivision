#pragma once

#include "render/gl_api.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct engine_studio_api_s;

namespace sdiv {

struct ScoreboardPlayer {
    int index = 0;            // 1..32
    bool connected = false;
    bool isSelf = false;
    bool isSteamFriend = false;
    bool isBot = false;
    bool isSpectator = false;
    bool isDead = false;
    bool isMuted = false;
    bool hpHidden = false;
    bool apHidden = false;
    bool showExtras = true;

    std::string name;
    std::string steamPersona;
    uint64_t steamId64 = 0;
    std::string steamId2;     // STEAM_0:Y:Z or "BOT"
    std::string steamId64Str; // "7656119..." or ""

    int frags = 0;
    int deaths = 0;
    int health = 0;
    int armor = 0;
    int ping = 0;
    int loss = 0;
    int team = 0;             // Raw SC classification (16=Blue, 17=Red, 18=Yellow, 19=Green, 2=Co-op Player)
    int adminLevel = 0;       // 0=none, 1=admin, >=2=owner
    bool hasAvatarTex = false;
};

struct ScoreboardSnapshot {
    bool visible = false;
    bool pointerMode = false;
    bool intermission = false;
    bool isTeamPvp = false;
    std::string serverName;
    std::string mapName;
    std::string nextMap;
    int maxPlayers = 32;
    int totalOnline = 0;
    int avgPing = 0;
    int localPing = 0;
    int localLoss = 0;
    std::vector<ScoreboardPlayer> players;
};

class ScoreboardTracker {
public:
    static ScoreboardTracker& Instance();

    // Lifecycle & hooks
    void InstallHooks();
    void Shutdown();
    void ResetForNewMap();
    void SetEngineStudioApi(engine_studio_api_s* api);

    // UserMsg feeds
    void OnScoreInfo(int clientIndex, float frags, int deaths, int hp, int ap,
                     int team, bool hpHidden, bool apHidden, bool showExtras, int adminLevel);
    void OnServerName(const std::string& name);
    void OnNextMap(const std::string& nextMap);
    void OnSpectator(int clientIndex, bool isSpec);
    void OnPlayerDisconnect(int clientIndex);
    void OnVoiceMask(uint32_t serverBannedMask, int modEnable);
    void OnReqVoiceState();

    // +showscores / -showscores & interactive pointer state
    void SetHeld(bool held);
    bool IsHeld() const { return held_; }
    void SetIntermission(bool intermission);
    bool IsVisible() const;
    bool IsPointerMode() const { return pointerMode_ && IsVisible(); }
    void SetPointerMode(bool enabled);
    void CloseAll();
    void TogglePreview(double now);

    // Per-frame sync (lightweight when hidden; polls player_info_sc_t + Steam avatars when visible)
    void Update(double now, const gl::Api* gl);

    // Snapshot for UI rendering
    ScoreboardSnapshot BuildSnapshot() const;
    uint64_t GetPlayerSteamId64(int clientIndex) const;
    bool IsSteamFriend(uint64_t steamId64);

    // Steam avatar GL texture lookup for RmlRenderInterface ("$steam_avatar:<steamId64>")
    GLuint GetAvatarTexture(uint64_t steamId64) const;
    void ClearGlTextures();

    // Context menu actions
    bool OpenSteamProfile(uint64_t steamId64);
    bool CopyToClipboardUtf8(const std::string& text) const;
    bool ToggleMutePlayer(int clientIndex);
    bool IsPlayerMuted(int clientIndex) const;
    bool IsSteamIdMuted(uint64_t steamId64) const;
    void IssueVoteKick(int clientIndex);

    // Toast feedback (shown at bottom of scoreboard)
    void ShowToast(const std::string& msg, double now);
    bool HasActiveToast(double now) const { return !toastText_.empty() && now < toastExpireAt_; }
    const std::string& GetToastText() const { return toastText_; }

    // Scroll offset for 32-player tables
    void ScrollRows(int deltaRows);
    int GetScrollRows() const { return scrollRows_; }
    void ResetScroll() { scrollRows_ = 0; }

    static std::string FormatSteamId2(uint64_t steamId64);

private:
    ScoreboardTracker() = default;

    struct SlotRecord {
        bool scoreValid = false;
        int frags = 0;
        int deaths = 0;
        int hp = 100;
        int ap = 0;
        int team = 0;
        int adminLevel = 0;
        bool hpHidden = false;
        bool apHidden = false;
        bool showExtras = true;
        bool spectatorMsg = false;
        uint64_t cachedSteamId64 = 0;
        std::string cachedPersona;
        double lastPersonaTryAt = -100.0;
    };

    struct AvatarTexEntry {
        int steamImgHandle = 0;
        GLuint texId = 0;
        bool noAvatar = false;
        double nextPollAt = 0.0;
    };

    bool EnsureSteamBound();
    uint64_t QueryLocalSteamId();
    std::string QuerySteamPersona(uint64_t steamId64);
    void PollSteamAvatar(uint64_t steamId64, double now, const gl::Api& gl);
    void SyncVoiceBanToServer(bool force);

    engine_studio_api_s* studioApi_ = nullptr;
    SlotRecord slots_[33]{};

    std::string serverName_;
    std::string nextMap_;

    bool hooksInstalled_ = false;
    bool held_ = false;
    bool pinned_ = false;
    bool pointerMode_ = false;
    bool intermission_ = false;
    bool previewActive_ = false;
    double previewExpireAt_ = -100.0;
    int scrollRows_ = 0;

    std::unordered_set<uint64_t> mutedSteamIds_;
    uint32_t ackedBanMask_ = 0;
    int serverVoiceModEnable_ = -1;
    double lastVoiceSyncAt_ = -100.0;

    // Dynamic SteamAPI bindings (0 static DLL dependencies!)
    bool steamChecked_ = false;
    void* steamUser_ = nullptr;
    void* steamFriends_ = nullptr;
    void* steamUtils_ = nullptr;
    std::unordered_map<uint64_t, AvatarTexEntry> avatarCache_;

    std::string toastText_;
    double toastExpireAt_ = -100.0;
};

} // namespace sdiv
