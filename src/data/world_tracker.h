#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

struct engine_studio_api_s;
struct cl_entity_s;
typedef struct cl_entity_s cl_entity_t;

namespace sdiv {

struct SquadColorRgb {
    uint8_t r = 56;
    uint8_t g = 216;
    uint8_t b = 255;
    const char* hex = "#38D8FF";
};

struct SquadMember {
    int playerIndex = 0;
    bool valid = false;
    bool isSpectator = false;
    bool isRogue = false; // Hostile / PvP agent (different team or hidden ScoreInfo)
    bool hasRogueVitals = false; // Server provided real-time Rogue HP/AP (Division 2 Dark Zone style)
    bool hasWorldPos = false;
    bool onScreen = false;
    bool behindWall = false;  // Occluded by world wall
    bool showBar = false;     // Whether WorldHudRenderer draws GL 3D HP/AP bar
    bool compactPill = false; // Whether UiHost renders centered compact pill instead of bar-aligned tag
    std::string name;
    int level = 0; // NullplayXP level (0 if unavailable)
    int health = 100;
    int maxHealth = 100;
    int armor = 0;
    int maxArmor = 100;
    int team = 0;
    float worldPos[3] = {0.0f, 0.0f, 0.0f};
    float distMeters = 0.0f;
    float screenX = 0.0f;
    float screenY = 0.0f;
    float screenScale = 1.0f;
    float stackOffsetY = 0.0f;
    double lastScoreAt = 0.0;
};

struct WorldMobBar {
    int entIndex = 0;
    float worldPos[3] = {0.0f, 0.0f, 0.0f};
    float targetRatio = 1.0f;
    float displayRatio = 1.0f;
    float trailRatio = 1.0f;
    float spriteScale = 0.22f;
    uint8_t r = 255;
    uint8_t g = 40;
    uint8_t b = 40;
    bool isAlly = false;
    bool isMachine = false;
    bool isBoss = false;
    bool isNative = false;
    bool isProto = false;
    std::string displayName;
    std::string crosshairName;
    double lastSeenAt = 0.0;
    double protoExpireAt = 0.0;

    // Projected render-frame screen coordinates
    bool visible = false;
    float screenX = 0.0f;
    float screenY = 0.0f;
    float distUnits = 0.0f;
    float barWidthPx = 56.0f;
    float alpha = 1.0f;
};

struct WorldDamagePop {
    bool active = false;
    float worldPos[3] = {0.0f, 0.0f, 0.0f};
    float velRight = 0.0f;
    float velUp = 58.0f;
    int damage = 0;
    int flags = 0;       // bit0=heavy, bit1=kill, bit2=ally, bit3=headshot
    int motionStyle = 0; // 0=Arc, 1=FloatUp, 2=Fountain, 3=BurstPop
    double startTime = 0.0;
    float duration = 0.92f;
};

struct RadarPlayerBlip {
    int playerIndex = 0;
    float worldPos[3] = {0.0f, 0.0f, 0.0f};
    bool isRogue = false;
    bool isAlive = true;
};

struct LocalHostileEnt {
    int entIndex = 0;
    const void* lastModelPtr = nullptr;
    float worldPos[3] = {0.0f, 0.0f, 0.0f};
    float headOffsetZ = 68.0f;
    bool isBoss = false;
    std::string cleanName;
    double lastSeenAt = 0.0;
};

struct RadarServerState {
    bool serverActive = false;
    uint32_t farMask16 = 0;
    uint32_t nearMask8 = 0;
    bool inConflict = false;
    double lastSyncAt = -100.0;
    std::vector<std::pair<float, float>> bossOffsetsMeters;
};

struct TrackedGrenade {
    int entIndex = 0;
    bool armed = false;     // Live explosive flag
    bool isPreview = false;
    bool isSatchel = false;
    bool isDirectProj = false; // Fast direct-fire projectile (RPG/HVR/M203/Spore): only warn when approaching or stopped!
    bool hasMotion = false;
    bool approaching = true;   // True when moving toward player or resting nearby
    float initialPos[3] = {0.0f, 0.0f, 0.0f};
    float initialAng[3] = {0.0f, 0.0f, 0.0f};
    float prevPos[3] = {0.0f, 0.0f, 0.0f};
    float worldPos[3] = {0.0f, 0.0f, 0.0f};
    double firstSeenAt = 0.0;
    double lastSeenAt = 0.0;
    double prevPosAt = 0.0;
    double expireAt = 0.0;

    // Projected render-frame output
    bool visible = false;
    bool offScreen = false;
    float screenX = 0.0f;
    float screenY = 0.0f;
    float dirAngleRad = 0.0f; // Screen-space direction from center toward off-screen grenade
    float distMeters = 0.0f;
    float danger = 0.0f;      // 0..1 (1 = lethal close range)
};

enum class LootKind : uint8_t {
    Weapon = 0,      // High-End Gold-Orange (#FFB828)
    HeavyWeapon = 1, // Exotic Coral-Red (#FF5034)
    Medkit = 2,      // Gear-Set Emerald (#30F28A)
    Armor = 3,       // Tactical Cyan (#3CD8FF)
    Ammo = 4,        // Superior Purple (#CE64FF)
};

struct TrackedLootItem {
    int entIndex = 0;
    LootKind kind = LootKind::Weapon;
    std::string displayName;
    std::string weaponSpriteName; // e.g. "weapon_shotgun" for real silhouette lookup via WeaponIconCache
    std::string modelPath;        // Full ground model path (e.g. "models/nullplay/weapon/ins2/grease/w_grease.mdl")
    float worldPos[3] = {0.0f, 0.0f, 0.0f};
    float floorZ = 0.0f;
    bool hasFloorZ = false;
    bool isPreview = false;
    double lastSeenAt = 0.0;
    double expireAt = 0.0;
};

struct NearbyAllyInfo {
    int playerIndex = 0;
    std::string name;
    float distMeters = 0.0f;
};

struct DownedAgentRing {
    int playerIndex = 0;
    bool active = false;
    bool isPreview = false;
    float worldPos[3] = {0.0f, 0.0f, 0.0f};
    float floorZ = 0.0f;
    bool hasFloorZ = false;
    double downSince = 0.0;
    double lastSeenAt = 0.0;
    double expireAt = 0.0;
    float reviveProgress = 0.0f; // 0..1 green medical fill ring
    bool beingRevived = false;
    bool reviveBurst = false;    // 0.65s emerald completion expand flash
    double reviveBurstAt = -100.0;
};

class WorldTracker {
public:
    static WorldTracker& Instance();

    void Reset();
    void SetEngineStudioApi(engine_studio_api_s* api) { studioApi_ = api; }
    void OnScoreInfo(int clientIndex, int hp, int ap, int team,
                     bool hpHidden, bool apHidden, bool showExtras, double now);
    void OnPlayerDisconnect(int clientIndex);
    void OnSquadLevel(int clientIndex, int level);
    void OnServerPvpSync(bool active, const std::string& packed, double now);
    void OnServerRadarSync(uint32_t farMask16, uint32_t nearMask8, bool inConflict,
                           const std::string& bossPacked, double now);
    void AddWorldDamagePop(const float pos[3], int damage, int flags, double now);
    void AddSampleGrenade(double now);
    void AddSampleWorldVfx(double now);
    void OnServerMobHp(int entIndex, const float pos[3], int hp, int maxHp, int flags,
                       const std::string& name, double now);
    void OnCreateBlood(const float pos[3], int size, double now);
    void OnNativeCrosshairTarget(const std::string& name, bool isHostile, bool isAlly,
                                 int health, int maxHealth, double now);
    void OnTargetInfoBreakable(double now);
    bool LookupPlayerMaxVitals(const std::string& name, int& outMaxHp, int& outMaxAp) const;
    bool LookupPlayerTargetMeta(const std::string& name, int& outMaxHp, int& outMaxAp,
                                int& outLevel, float& outDistMeters) const;
    static SquadColorRgb GetSquadColor(int playerIndex, int colorMode);

    // Called from HUD_AddEntity. Returns false to suppress vanilla GoldSrc sprite rendering.
    bool OnAddEntity(int type, cl_entity_t* ent, const char* modelName);

    // Called from HUD_Frame to advance animations & prune expired entries.
    void Update(double now, float dt);

    // Called from UiHost::RenderFrame AFTER R_RenderView has updated gWorldToScreen & interpolated entities.
    void ProjectForRender(int viewportWidth, int viewportHeight);

    // Exact engine/Renderer.dll World-to-Screen projection via pTriAPI->WorldToScreen
    static bool ProjectWorldToScreen(const float worldPos[3], int viewportWidth, int viewportHeight,
                                     float& outX, float& outY, float& outDistUnits);
    static bool HasWorldLineOfSight(const float start[3], const float end[3]);

    const std::vector<SquadMember>& GetSquad2D() const { return squad2D_; }
    int GetTotalTeammateCount() const { return totalTeammates_; }
    const std::vector<SquadMember>& GetSquad3D() const { return squad3D_; }
    const std::vector<WorldMobBar>& GetMobBars() const { return renderMobBars_; }
    const std::vector<WorldDamagePop>& GetDamagePops() const { return dmgPops_; }
    const std::vector<TrackedGrenade>& GetGrenades() const { return renderGrenades_; }
    const std::vector<RadarPlayerBlip>& GetRadarBlips() const { return radarBlips_; }
    const std::vector<LocalHostileEnt>& GetLocalHostiles() const { return localHostiles_; }
    const std::vector<TrackedLootItem>& GetLootItems() const { return lootItems_; }
    const std::vector<DownedAgentRing>& GetDownedRings() const { return downedRings_; }
    const RadarServerState& GetRadarState() const { return radarState_; }
    int GetPlayerTeam(int clientIndex) const {
        return (clientIndex >= 1 && clientIndex <= 32 && scoreSlots_[clientIndex].valid)
                   ? scoreSlots_[clientIndex].team
                   : 0;
    }
    bool IsEntityMarkedAllyByMobBar(const float pos[3]) const;
    bool IsInConflict() const;
    bool FindNearestAliveTeammate(std::string& outName, float& outDistMeters) const;
    std::vector<NearbyAllyInfo> FindNearestAliveTeammates(int maxCount = 3) const;
    bool GetPlayerVitalsByIndex(int clientIndex, std::string& outName, int& outHp, int& outAp, bool& outDead) const;

private:
    WorldTracker() = default;

    struct RawScoreSlot {
        bool valid = false;
        bool hpHidden = false;
        bool apHidden = false;
        bool showExtras = true;
        int health = 100;
        int maxHealth = 100;
        int armor = 0;
        int maxArmor = 100;
        int team = 0;
        double updatedAt = 0.0;
        std::string lastName;
    };

    struct LivePlayerPose {
        bool valid = false;
        bool hasCorpseModel = false;
        int weaponModelIndex = 0;
        float origin[3] = {0.0f, 0.0f, 0.0f};
        float headZ = 44.0f;
        double lastSeenAt = 0.0;
    };

    struct PvpHostileSlot {
        bool isHostile = false;
        int health = 100;
        int armor = 0;
    };

    RawScoreSlot scoreSlots_[33]{};
    LivePlayerPose livePoses_[33]{};
    PvpHostileSlot pvpHostiles_[33]{};
    bool serverPvpActive_ = false;
    double lastPvpSyncAt_ = -100.0;
    double serverPvpOffAt_ = -100.0;
    int squadLevels_[33]{};
    float tm3dStackOffY_[33]{};
    bool tm3dWasShown_[33]{};
    float lastUpdateDt_ = 0.016f;
    bool popSideToggle_ = false;
    std::vector<SquadMember> squad2D_;
    std::vector<SquadMember> squad3D_;
    int totalTeammates_ = 0;

    std::vector<WorldMobBar> mobBars_;
    std::vector<WorldMobBar> renderMobBars_;
    std::vector<WorldDamagePop> dmgPops_;
    std::vector<TrackedGrenade> grenades_;
    std::vector<TrackedGrenade> renderGrenades_;
    std::vector<RadarPlayerBlip> radarBlips_;
    std::vector<LocalHostileEnt> localHostiles_;
    std::vector<LocalHostileEnt> localAllies_;
    std::vector<TrackedLootItem> lootItems_;
    std::vector<DownedAgentRing> downedRings_;
    DownedAgentRing downedSlots_[33]{};
    DownedAgentRing previewDownedRing_{};
    engine_studio_api_s* studioApi_ = nullptr;
    RadarServerState radarState_{};
    int trackedBreakableEnt_ = 0;
    double trackedBreakableSeenAt_ = -100.0;
    uint32_t rngState_ = 0x13579BDFu;
};

} // namespace sdiv
