#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace sdiv {

enum BridgeCap : uint32_t {
    BridgeCap_Xp    = 1u << 0,
    BridgeCap_Boss  = 1u << 1,
    BridgeCap_Hit   = 1u << 2,
    BridgeCap_Dmg   = 1u << 3,
    BridgeCap_MobHp = 1u << 4,
    BridgeCap_Wpn   = 1u << 5,
    BridgeCap_Buff  = 1u << 6,
    BridgeCap_Panel = 1u << 7,
    BridgeCap_Radar = 1u << 8,
    BridgeCap_Pvp   = 1u << 9,
    BridgeCap_All   = 0xFFFFFFFFu
};

struct BridgeBuffItem {
    std::string timeTag; // "16s" or "--"
    std::string label;
    bool isRune = false; // R=cyan/blue accent, D=orange/gold accent
    bool isPermanent = false;
    float remainSec = -1.0f;
};

struct KillFeedRow {
    int seq = 0;
    std::string mob;
    std::vector<std::string> tags;
    int pts = 0;
    double bornAt = 0.0;
    double expireAt = 0.0;
    float alpha = 1.0f;
    float slideX = 0.0f;
};

struct ActionFeedRow {
    std::string kind; // "heal", "dodge", "bonus", "info"
    std::string text;
    double bornAt = 0.0;
    double expireAt = 0.0;
    float alpha = 1.0f;
    float slideX = 0.0f;
};

struct StreakSummaryState {
    bool active = false;
    int kills = 0;
    int basePts = 0;
    float mult = 1.0f;
    float score = 0.0f;
    int totalXp = 0;
    double bornAt = 0.0;
    double expireAt = 0.0;
    float remainPct = 0.0f;
    float maxSec = 3.0f;
    float alpha = 1.0f;
    float slideX = 0.0f;
    std::vector<std::string> fallbackLines;
};

struct BridgeXpState {
    bool active = false;
    double expireTime = 0.0;

    std::string prestige; // "P3" or ""
    int level = 0;
    bool hasLevel = false;

    bool hasXp = false;
    int xp = 0;
    int xpNeed = 100;
    float targetXpPct = 0.0f;
    float displayXpPct = 0.0f;
    float gainPreviewPct = 0.0f;
    int recentGainXp = 0;
    double gainFadeAt = 0.0;
    double lastLiveXpAt = -100.0;
    float gainAlpha = 0.0f;
    std::string multBadge;

    // Level-up burst animation + top banner
    bool levelUpActive = false;
    int levelUpLevel = 0;
    int levelUpCount = 0;
    double levelUpStartAt = 0.0;
    double levelUpEndAt = 0.0;
    float levelUpAlpha = 0.0f;

    // Killstreak state
    bool streakActive = false;
    int streakCount = 0;
    int streakTier = 0; // 0..4
    std::string streakTierName;
    int streakAddPt = 0;
    float streakMult = 1.0f;
    std::string streakDetail;
    float streakRemainSec = 0.0f;
    float streakMaxSec = 5.0f;
    float streakTimerPct = 0.0f;
    bool isMilestoneFlash = false;
    float streakPop = 0.0f;
    float killFlash = 0.0f;
    float streakEnter = 1.0f;

    std::vector<KillFeedRow> killRows;
    std::vector<ActionFeedRow> actionRows;
    StreakSummaryState summary{};
    std::vector<BridgeBuffItem> buffBadges;
};

struct BridgeBossEntry {
    std::string affix;
    std::string name;
    int hp = 0;
    int maxHp = 1;
    float pct = 100.0f;
    float trailPct = 100.0f;
};

struct BridgeBossRank {
    int rank = 1;
    std::string name;
    std::string damage;
};

struct BridgeBossState {
    bool active = false;
    bool fadingOut = false;
    double bornAt = 0.0;
    double expireTime = 0.0;
    double lastBossSeenAt = -100.0;
    float alpha = 1.0f;
    float slideY = 0.0f;
    std::vector<BridgeBossEntry> bosses;
    std::vector<BridgeBossRank> rankings;
};

struct HitTargetEntry {
    bool isDead = false;
    bool isAlly = false;
    bool isBreakable = false;
    bool isInvincible = false;
    std::string affix;
    std::string name;
    int hp = 0;
    int maxHp = 1;
    int lastDmg = 0;
    std::string extra;
    float pct = 100.0f;
    float trailPct = 100.0f;
    float hitFlash = 0.0f;
};

struct BridgeHitState {
    bool active = false;
    bool fadingOut = false;
    double bornAt = 0.0;
    double expireTime = 0.0;
    float alpha = 1.0f;
    float slideY = 0.0f;
    std::vector<HitTargetEntry> targets;
};

struct BridgePanelItem {
    std::string slotId;
    int channel = 3;
    int r = 255;
    int g = 180;
    int b = 80;
    std::string rawText;
    std::vector<std::string> lines;
    double bornAt = 0.0;
    double expireTime = 0.0;
    double updatedAt = 0.0;
    float alpha = 1.0f;
    float slidePx = 0.0f;
};

struct WeaponSpecState {
    bool active = false;
    std::string rawName;
    std::string displayName;
    std::string category;
    std::string dmg;
    int rpm = 0;
    int clip = 0;
    int range = 0;
    std::string reloadSec;
    std::string deploySec;
    std::string recoilPair;
    std::string spreadPair;
    int attCount = 0;
    std::vector<std::string> attachments;
    double bornAt = 0.0;
    double expireTime = 0.0;
    float alpha = 1.0f;
    float slideX = 0.0f;
};

// Open Server Bridge Protocol v1 (\x01SDIV| over HUD_PRINTCONSOLE TextMsg)
// Completely server-agnostic: any Sven Co-op server can drive Division 2 HUD modules.
class ServerBridge {
public:
    static ServerBridge& Instance();

    void Reset();
    bool HandleServerPacket(const std::string& payload, double now, bool fromRealServer = true);
    void Update(double now, float dt);

    bool IsConnected() const { return connected_; }
    int GetProtoVer() const { return protoVer_; }
    const std::string& GetServerName() const { return serverName_; }
    uint32_t GetCaps() const { return caps_; }
    bool HasCap(uint32_t capBit) const { return (caps_ & capBit) != 0; }
    void SetDisconnected() {
        connected_ = false;
        protoVer_ = 0;
        serverName_.clear();
        caps_ = BridgeCap_All;
    }

    const BridgeXpState& GetXpState() const { return xp_; }
    const BridgeBossState& GetBossState() const { return boss_; }
    const BridgeHitState& GetHitState() const { return hit_; }
    const WeaponSpecState& GetWeaponSpec() const { return weaponSpec_; }
    const BridgePanelItem* GetEmergencyPanel() const;
    const BridgePanelItem* GetFiremodePanel() const;
    const BridgePanelItem* GetWeaponTelemetryPanel() const;
    std::vector<const BridgePanelItem*> GetAuxPanels() const;

private:
    ServerBridge() = default;

    static std::string Trim(const std::string& s);
    static std::vector<std::string> Split(const std::string& s, char delim);

    bool connected_ = false;
    int protoVer_ = 0;
    std::string serverName_;
    uint32_t caps_ = BridgeCap_All;

    BridgeXpState xp_{};
    BridgeBossState boss_{};
    BridgeHitState hit_{};
    WeaponSpecState weaponSpec_{};
    std::vector<BridgePanelItem> panels_;
};

} // namespace sdiv
