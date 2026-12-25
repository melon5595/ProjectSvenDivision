#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace sdiv {

struct NotifyEntry {
    std::string text;
    int repeatCount = 1;
    double bornAt = 0.0;
    double expireAt = 0.0;
    float alpha = 1.0f;
    float slideX = 0.0f;
};

struct CenterPrintState {
    bool active = false;
    std::vector<std::string> lines;
    double bornAt = 0.0;
    double expireAt = 0.0;
    float alpha = 0.0f;
    float slideY = 0.0f;
};

enum class TargetKind {
    Unknown = 0,
    Enemy,
    Player,
    Ally,
    Neutral,
    Breakable
};

struct TargetInfoState {
    bool active = false;
    bool isHostile = false;
    bool isAlly = false;
    TargetKind kind = TargetKind::Unknown;
    std::string displayName;
    std::string roleTag;
    bool hasHealth = false;
    bool isInvincible = false;
    bool killed = false;
    int health = 0;
    int maxHealth = 100;
    float trailHealth = 0.0f;
    bool hasArmor = false;
    int armor = 0;
    int maxArmor = 100;
    float distMeters = -1.0f;
    int playerLevel = 0;
    std::string extraMeta;
    std::vector<std::string> tags;
    double tagsUpdatedAt = -100.0;
    std::vector<std::string> lines;
    double bornAt = 0.0;
    double lastUpdatedAt = -100.0;
    double expireAt = 0.0;
    float alpha = 0.0f;
    float slideY = 0.0f;
};

struct TextMenuSpan {
    char color = 'w'; // 'w'=white, 'y'=amber/gold, 'r'=crimson, 'd'=dim
    std::string text;
};

struct TextMenuLine {
    int slotNum = 0;       // 0 = title/header/info line, 1..9 = keys 1..9, 10 = key 0
    bool selectable = false;
    bool isBlank = false;
    bool isExitOrNav = false; // 0/8/9 navigation styling
    std::vector<TextMenuSpan> spans;
    std::vector<TextMenuSpan> rightSpans;
};

struct TextMenuState {
    bool displayed = false;
    bool visible = false; // stays true briefly during smooth close fade
    bool isASMenu = false;
    int validSlots = 0;
    double bornAt = 0.0;
    double shutoffAt = -1.0; // < 0 means stays open until chosen/cleared
    double closeAt = -1.0;
    float alpha = 0.0f;
    float slideX = 0.0f;
    std::string title;
    std::string subtitle;
    std::string pageTag;
    std::vector<TextMenuLine> lines;
};

struct VoteState {
    bool displayed = false;
    bool visible = false;
    int voteType = 0;
    int castChoice = 0; // 0=none, 1=yes, 2=no (brief confirm highlight before slide-out)
    std::string prompt;
    std::string yesLabel;
    std::string noLabel;
    double bornAt = 0.0;
    double castAt = -1.0;
    double expireAt = -1.0;
    double closeAt = -1.0;
    float alpha = 0.0f;
    float slideX = 0.0f;
};

enum class ChatCategory {
    Player = 0,
    System = 1
};

enum class ChatSubKind {
    Player = 0,
    Team,
    System
};

struct LocalDeathInfo {
    bool valid = false;
    std::string killerName;
    std::string causeLabel;
    bool isSuicide = false;
    double diedAt = -100.0;
};

struct ChatEntry {
    uint64_t id = 0;
    ChatCategory category = ChatCategory::System;
    ChatSubKind subKind = ChatSubKind::System;
    int senderIndex = 0;
    int senderTeam = 0;    // Vanilla Sven Co-op ScoreInfo team color (1/16=Blue, 2/17=Red, 3/18=Yellow, 4/19=Green, 0=Default)
    uint64_t senderSteamId64 = 0;
    bool isSelf = false;
    bool isDead = false;
    std::string timeStr;   // "HH:MM"
    std::string chanLabel; // "全局" / "小队" / "系统"
    std::string senderName;
    std::string body;
    double bornAt = 0.0;
};

// Unified router for native GoldSrc / Sven Co-op system UI streams:
//   - HUD_PRINTNOTIFY  (TextMsg dest=1) -> Top-Left Division 2 Tactical Notify Stream
//   - HUD_PRINTCENTER  (TextMsg dest=4) -> Upper-Center Holographic Alert (Full UTF-8 CJK!)
//   - ShowMenu / CTextMenu              -> Mid-Left Division 2 Frosted Interactive Menu
class SystemUiRouter {
public:
    static SystemUiRouter& Instance();

    void Reset();
    void Update(double now, float dt);

    void AddNotify(const std::string& text, double now);
    void SetCenterPrint(const std::string& text, double now, float duration = 4.2f);
    void SetTargetInfo(const std::string& text, int r, int g, int b, float holdTime, double now);
    void NotifyTargetKilled(const std::string& nameHint, double now);
    void HandleShowMenu(int validSlots, int displaySec, int bitsRaw, const std::string& chunk, double now);
    void HandleVoteMenu(int voteType, const std::string& prompt, const std::string& yesLabel,
                        const std::string& noLabel, double now);
    void HandleEndVote(double now);

    // Pass-through local death cause spy for AGENT DOWN panel (never suppresses vanilla DeathMsg or Notify)
    void RecordLocalDeathMsg(int killerIdx, int victimIdx, const std::string& weaponRaw, double now);
    void TryRecordLocalDeathText(const std::string& text, double now);
    const LocalDeathInfo& GetLastLocalDeath() const { return lastLocalDeath_; }
    void ClearLastLocalDeath() { lastLocalDeath_ = LocalDeathInfo{}; }

    // Division 2 Dual-State Chatbox (SayText + HUD_PRINTTALK)
    void AddChatRawSayText(int senderIndex, const std::string& rawText, double now);
    void AddChatPlayer(int senderIndex, const std::string& senderName, const std::string& body,
                       bool isTeam, bool isDead, bool isSelf, double now);
    void AddChatSystem(const std::string& text, double now);
    void SetChatTab(int tab);       // 0=全部, 1=玩家, 2=系统
    int GetChatTab() const { return chatTab_; }
    void ScrollChat(int deltaLines); // +up (older), -down (newer)
    void ResetChatScroll() { chatScroll_ = 0; }
    int GetChatScroll() const { return chatScroll_; }
    const std::vector<ChatEntry>& GetChatLog() const { return chatLog_; }
    double GetLastChatActivityAt() const { return lastChatAt_; }

    // Called from HUD_Key_Event. Returns true if an active CTextMenu / Vote consumed the key.
    bool HandleMenuKeyEvent(int down, int keynum, const char* binding);
    bool SelectMenuSlot(int slot);
    bool HandleVoteKeyEvent(int down, int keynum, const char* binding);
    bool CastVote(bool yes);

    // Vanilla menu/vote passthrough guards (so WeaponSelector never steals slot keys when takeover is OFF!)
    bool ShouldPassKeyToVanillaMenu(int down, int keynum, const char* binding);
    bool ShouldPassKeyToVanillaVote(int down, int keynum, const char* binding);

    bool IsMenuDisplayed() const { return menu_.displayed; }
    bool IsVoteDisplayed() const { return vote_.displayed; }
    const std::vector<NotifyEntry>& GetNotifies() const { return notifies_; }
    const CenterPrintState& GetCenterPrint() const { return center_; }
    const TargetInfoState& GetTargetInfo() const { return targetInfo_; }
    const TextMenuState& GetTextMenu() const { return menu_; }
    const VoteState& GetVoteState() const { return vote_; }

private:
    SystemUiRouter() = default;

    void ParseMenuBody(const std::string& raw, int validSlots, double now);
    void StartMenuClose(double now);
    void StartVoteClose(double now);

    std::vector<NotifyEntry> notifies_;
    CenterPrintState center_{};
    TargetInfoState targetInfo_{};
    std::string lastTargetPeakKey_;
    int lastTargetPeakHp_ = 0;
    int lastTargetPeakAp_ = 0;
    TextMenuState menu_{};
    VoteState vote_{};
    std::vector<ChatEntry> chatLog_;
    uint64_t nextChatId_ = 1;
    LocalDeathInfo lastLocalDeath_{};
    int chatTab_ = 0;    // 0=all, 1=player, 2=system
    int chatScroll_ = 0; // lines scrolled up from bottom
    double lastChatAt_ = -100.0;

    bool waitingForMore_ = false;
    std::string pendingMenuRaw_;
};

} // namespace sdiv
