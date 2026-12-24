#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace sdiv {

enum BridgeCap : uint32_t {
    BridgeCap_Dmg     = 1u << 3,
    BridgeCap_MobHp   = 1u << 4,
    BridgeCap_Wpn     = 1u << 5,
    BridgeCap_Buff    = 1u << 6,
    BridgeCap_Panel   = 1u << 7,
    BridgeCap_Radar   = 1u << 8,
    BridgeCap_Pvp     = 1u << 9,
    BridgeCap_Widgets = 1u << 10,
    BridgeCap_All     = 0xFFFFFFFFu
};

struct BridgeBuffItem {
    std::string timeTag; // "16s" or "--"
    std::string label;
    bool isRune = false; // R=cyan/blue accent, D=orange/gold accent
    bool isPermanent = false;
    float remainSec = -1.0f;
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

// Open Bridge v2 Declarative Building-Block Widget System (WDEF / WBLK / WOPT / WSET / WCLR)
enum class WidgetBlockType {
    Header = 0, // hdr: diamond + title + optional right badge
    Text,       // text: single or multi-line text (sm / md / lg / sub)
    Bar,        // bar: animated progress / HP bar (thin / thick / hero / hairline)
    Kv,         // kv: left label + right Rajdhani telemetry value
    Pills,      // pills: compact colored status pill strip
    Timer,      // timer: 60fps local countdown progress bar (zero server spam!)
    Divider,    // sep: subtle Division 2 horizontal divider
    Row2,       // row2: 2-column compact telemetry tile ("k1:v1;k2:v2")
    List,       // list: ranked / feed rows (default vertical or "chips" horizontal strip)
    TagRow,     // tagrow: colored pill badge + inline description ("tag:color:desc")
    Meter,      // meter: compact Division 2 unit/target bar ("flags;affix;name;hp/max;dmg;extra")
    WpnIcon,    // wpnicon: native .spr weapon silhouette + name + category + optional stats
    Grid,       // grid: multi-column Division 2 stat row ("k1:v1;k2:v2;...")
    Hero,       // hero: large Rajdhani counter with pop animation + 60fps local countdown bar
    Feed        // feed: client-queued rolling event feed with per-item slide-in / fade-out
};

struct WidgetFeedEntry {
    std::string kind;
    std::string left;
    std::string tags;
    std::string right;
    double bornAt = 0.0;
    double expireAt = 0.0;
    float alpha = 1.0f;
    float slideX = 0.0f;
};

struct BridgeWidgetBlock {
    WidgetBlockType type = WidgetBlockType::Text;
    std::string key;       // Data key bound by WSET (e.g. "hp", "cd", "tags")
    std::string label;     // Static label or fallback text
    std::string colorHex;  // Optional accent/text hex "#RRGGBB"
    std::string styleArg;  // Extra token: "sm"/"lg"/"sub", "thin"/"thick"/"hero"/"hairline", "chips", badge key
    std::string optKey;    // Optional WOPT bool key: hides block at 0ms when player disables option
    std::string descOptKey;// Optional WOPT bool key for TagRow: hides inline description when OFF (keeps pill!)
    std::string dmgOptKey; // Optional WOPT bool key for Meter: toggles "-dmg" readout at 0ms
    std::string deadOptKey;// Optional WOPT bool key for Meter: toggles dead entry retention at 0ms
    std::string lastEntityKey; // Tracks target/boss identity so trail resets cleanly on target swap
    float smoothPct = 0.0f;
    float targetPct = 0.0f;
    float trailPct = 0.0f;
    float previewPct = 0.0f;
    int recentDelta = 0;
    double deltaFadeAt = 0.0;
    float deltaAlpha = 0.0f;
    float timerRemain = 0.0f;
    float timerMax = 1.0f;
    int heroLastCount = 0;
    float heroPop = 0.0f;
    float heroFlash = 0.0f;
    float heroEnter = 0.0f;
    std::vector<WidgetFeedEntry> feedItems;
};

struct BridgeWidgetOpt {
    std::string key;
    std::string label;
    bool defaultVal = true;
};

struct BridgeWidgetPrefs {
    bool hasEnabled = false;
    bool enabled = true;
    bool hasScale = false;
    float scale = 1.0f;
    bool hasPos = false;
    float xPct = 2.0f;
    float yPct = 42.0f;
    std::unordered_map<std::string, bool> opts;
};

struct BridgeWidget {
    std::string id;
    std::string title;
    std::string style = "frosted"; // "frosted", "minimal", "banner", "frameless", "frameless_c"
    std::string accentHex = "#4CE0FF";
    float defX = 2.0f;             // Default X percent (0..100, >=50 auto right-aligns unless centered)
    float defY = 42.0f;            // Default Y percent (0..100)
    float widthDp = 264.0f;        // Default width in dp (140..720)
    bool hasWpnIcon = false;       // True when widget contains a WpnIcon block or $wpn_icon template (suppresses native card)
    std::string templateRml;       // Optional sandboxed HTML/RML+CSS template (WTPL / WTPL+, max 4096B)
    std::vector<BridgeWidgetBlock> blocks;
    std::vector<BridgeWidgetOpt> options;
    std::unordered_map<std::string, std::string> values;
    std::unordered_map<std::string, double> valueUpdatedAt;

    bool active = false;
    bool persistent = false;       // true when durSec <= 0
    double bornAt = 0.0;
    double expireTime = 0.0;
    float alpha = 1.0f;
    float slidePx = 0.0f;
};

// Open Server Bridge Protocol v1/v2 (\x01SDIV| over HUD_PRINTCONSOLE TextMsg)
// Completely server-agnostic: any Sven Co-op server can drive Division 2 HUD modules & custom Widgets.
class ServerBridge {
public:
    static ServerBridge& Instance();

    void Reset();
    void ResetTransientForInitHud();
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
        widgets_.clear();
    }

    const std::vector<BridgeBuffItem>& GetBuffBadges() const { return buffBadges_; }
    double GetBannerPulseStartAt() const { return bannerPulseStartAt_; }
    const BridgePanelItem* GetEmergencyPanel() const;
    const BridgePanelItem* GetFiremodePanel() const;
    const BridgePanelItem* GetWeaponTelemetryPanel() const;
    std::vector<const BridgePanelItem*> GetAuxPanels() const;

    // Open Bridge v2 Declarative Widgets + Per-Server Persistent Player Preferences
    const std::vector<BridgeWidget>& GetWidgets() const { return widgets_; }
    const BridgeWidget* FindWidget(const std::string& id) const;
    bool IsWidgetEnabled(const std::string& id) const;
    float GetWidgetScale(const std::string& id) const;
    float GetWidgetX(const std::string& id) const;
    float GetWidgetY(const std::string& id) const;
    bool GetWidgetOpt(const std::string& id, const std::string& optKey, bool defaultVal = true) const;

    void SetWidgetEnabled(const std::string& id, bool enabled);
    void SetWidgetScale(const std::string& id, float scale);
    void SetWidgetPos(const std::string& id, float xPct, float yPct);
    void ResetWidgetPos(const std::string& id);
    void ResetAllWidgetLayouts();
    void ResetAllWidgetPrefs();
    void SetWidgetOpt(const std::string& id, const std::string& optKey, bool value);
    void LoadWidgetPrefs();
    void SaveWidgetPrefs() const;

private:
    ServerBridge() = default;

    static std::string Trim(const std::string& s);
    static std::vector<std::string> Split(const std::string& s, char delim);
    std::string CurrentServerScope() const;
    std::string PrefKey(const std::string& id) const;
    BridgeWidget* FindWidgetMut(const std::string& id);
    void ApplyWidgetValues(BridgeWidget& w, const std::vector<std::string>& fields, size_t startIdx, double now);

    bool connected_ = false;
    int protoVer_ = 0;
    std::string serverName_;
    uint32_t caps_ = BridgeCap_All;

    std::vector<BridgeBuffItem> buffBadges_;
    double bannerPulseStartAt_ = -100.0;
    std::vector<BridgePanelItem> panels_;
    std::vector<BridgeWidget> widgets_;
    std::unordered_map<std::string, BridgeWidgetPrefs> widgetPrefs_;
    bool widgetPrefsLoaded_ = false;
};

} // namespace sdiv
