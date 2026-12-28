#include "render/ui_host.h"
#include "adapters/isac_router.h"
#include "adapters/server_bridge.h"
#include "adapters/system_ui_router.h"
#include "core/cvars.h"
#include "core/i18n.h"
#include "core/plugin.h"
#include "data/scoreboard_tracker.h"
#include "data/usermsg_hook.h"
#include "data/weapon_selector.h"
#include "data/world_tracker.h"
#include "render/config_menu.h"
#include "render/weapon_icon_cache.h"

#include <Interface/IMetaRenderer.h>
#include <Interface/VGUI/IGameUI.h>
#include <Interface/VGUI/IInput.h>
#include <Interface/VGUI/IPanel.h>
#include <Interface/VGUI/ISurface.h>
#include <RmlUi/Core.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>

// Mirror of MetaHookSv/Plugins/Renderer/src/gl_common.h FBO_Container_t (pinned layout)
struct FBO_Container_s {
    GLuint s_hBackBufferFBO;
    GLuint unused;
    GLuint s_hBackBufferDepthView;
    GLuint s_hBackBufferTex;
    GLuint s_hBackBufferTex2;
    GLuint s_hBackBufferTex3;
    GLuint s_hBackBufferTex4;
    GLuint s_hBackBufferDepthTex;
    GLuint s_hBackBufferStencilView;
    int iWidth;
    int iHeight;
    int iTextureColorFormat;
    int iTextureDepthFormat;
    char szFrameBufferName[64];
};

namespace sdiv {

namespace {

constexpr float kUiSupersample = 1.25f;

// Dynamic SDL2 / VGUI helpers for Hold-Alt CTextMenu cursor mode
int TmSdlGetRelativeMouseMode() {
    using Fn = int(__cdecl*)();
    if (HMODULE sdl = GetModuleHandleA("SDL2.dll")) {
        if (auto fn = reinterpret_cast<Fn>(GetProcAddress(sdl, "SDL_GetRelativeMouseMode"))) return fn();
    }
    return 0;
}
void TmSdlSetRelativeMouseMode(int enabled) {
    using Fn = int(__cdecl*)(int);
    if (HMODULE sdl = GetModuleHandleA("SDL2.dll")) {
        if (auto fn = reinterpret_cast<Fn>(GetProcAddress(sdl, "SDL_SetRelativeMouseMode"))) fn(enabled);
    }
}
void TmSdlShowCursor(int toggle) {
    using Fn = int(__cdecl*)(int);
    if (HMODULE sdl = GetModuleHandleA("SDL2.dll")) {
        if (auto fn = reinterpret_cast<Fn>(GetProcAddress(sdl, "SDL_ShowCursor"))) fn(toggle);
    }
}
void TmSdlDrainRelativeMotion() {
    using Fn = unsigned int(__cdecl*)(int*, int*);
    if (HMODULE sdl = GetModuleHandleA("SDL2.dll")) {
        if (auto fn = reinterpret_cast<Fn>(GetProcAddress(sdl, "SDL_GetRelativeMouseState"))) {
            int dx = 0, dy = 0;
            fn(&dx, &dy);
        }
    }
}
vgui::ISurface* TmGetVguiSurface() {
    if (HMODULE hHw = GetModuleHandleA("hw.dll")) {
        if (CreateInterfaceFn factory = Sys_GetFactory(reinterpret_cast<HINTERFACEMODULE>(hHw))) {
            return static_cast<vgui::ISurface*>(factory(VGUI_SURFACE_INTERFACE_VERSION, nullptr));
        }
    }
    return nullptr;
}

// Thin WndProc hook to intercept chatbox mousewheel, text drag-selection, right-click copy menu,
// and Ctrl+C ONLY while the chatbox is open, without ever disturbing gameplay or VGUI2 typing focus.
HWND g_chatWheelHwnd = nullptr;
WNDPROC g_chatWheelOrigProc = nullptr;
bool g_chatWheelIsUnicode = false;

LRESULT CALLBACK ChatWheelWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (IsPluginEnabled() && IsChatEnabled() && !ConfigMenu::Instance().IsOpen() &&
        UiHost::Instance().IsChatInputOpen()) {
        if (UiHost::Instance().HandleChatWndProc(hwnd, msg, wParam, lParam)) {
            return 0;
        }
    }
    if (g_chatWheelOrigProc) {
        return g_chatWheelIsUnicode
                   ? CallWindowProcW(g_chatWheelOrigProc, hwnd, msg, wParam, lParam)
                   : CallWindowProcA(g_chatWheelOrigProc, hwnd, msg, wParam, lParam);
    }
    return g_chatWheelIsUnicode ? DefWindowProcW(hwnd, msg, wParam, lParam)
                                : DefWindowProcA(hwnd, msg, wParam, lParam);
}

void BuildUtf8CpOffsets(const std::string& s, std::vector<size_t>& out) {
    out.clear();
    out.reserve(s.size() + 1);
    size_t i = 0;
    const size_t n = s.size();
    while (i < n) {
        out.push_back(i);
        const unsigned char c = static_cast<unsigned char>(s[i]);
        size_t adv = 1;
        if ((c & 0x80) == 0) adv = 1;
        else if ((c & 0xE0) == 0xC0) adv = 2;
        else if ((c & 0xF0) == 0xE0) adv = 3;
        else if ((c & 0xF8) == 0xF0) adv = 4;
        i = (i + adv <= n) ? (i + adv) : n;
    }
    out.push_back(n);
}

std::string SliceUtf8ByCp(const std::string& s, const std::vector<size_t>& offs, int startCp, int endCp) {
    if (offs.size() < 2) return {};
    const int total = static_cast<int>(offs.size()) - 1;
    const int a = std::clamp(startCp, 0, total);
    const int b = std::clamp(endCp, 0, total);
    if (a >= b) return {};
    return s.substr(offs[static_cast<size_t>(a)], offs[static_cast<size_t>(b)] - offs[static_cast<size_t>(a)]);
}

int ClassifyWordChar(const std::string& s, size_t pos, size_t len) {
    if (len == 0 || pos >= s.size()) return 0;
    if (len == 1) {
        const unsigned char c = static_cast<unsigned char>(s[pos]);
        if (c <= ' ') return 0;
        if (std::isalnum(c) || c == '_' || c == '-' || c == '.' || c == ':' || c == '/' ||
            c == '?' || c == '=' || c == '&' || c == '%' || c == '#' || c == '~' || c == '@' || c == '+') {
            return 1;
        }
        return 3;
    }
    // Common full-width CJK punctuation -> treat as separator class 3
    std::string_view ch(s.data() + pos, len);
    if (ch == "\xE3\x80\x80") return 0; // ideographic space
    static constexpr const char* kCjkPunct[] = {
        "\xEF\xBC\x8C", "\xE3\x80\x82", "\xEF\xBC\x81", "\xEF\xBC\x9F", "\xEF\xBC\x9B", "\xEF\xBC\x9A",
        "\xE3\x80\x81", "\xEF\xBC\x88", "\xEF\xBC\x89", "\xE3\x80\x90", "\xE3\x80\x91", "\xE3\x80\x8A",
        "\xE3\x80\x8B", "\xE2\x80\x9C", "\xE2\x80\x9D", "\xE2\x80\x98", "\xE2\x80\x99", "\xE3\x80\x8C",
        "\xE3\x80\x8D", "\xEF\xBC\x9E", "\xEF\xBC\x9C"
    };
    for (const char* p : kCjkPunct) {
        if (ch == p) return 3;
    }
    return 2;
}

std::string ExtractLinkOrSteamId(const std::string& text, bool& outIsSteamId) {
    outIsSteamId = false;
    std::string low = text;
    for (char& c : low) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    // 1. Check http:// or https:// URL
    size_t pos = low.find("https://");
    if (pos == std::string::npos) pos = low.find("http://");
    if (pos != std::string::npos) {
        size_t end = pos;
        while (end < text.size()) {
            unsigned char c = static_cast<unsigned char>(text[end]);
            if (c <= 0x20 || c >= 0x7F || c == '"' || c == '\'' || c == '<' || c == '>' ||
                c == '[' || c == ']' || c == '(' || c == ')') {
                break;
            }
            ++end;
        }
        while (end > pos && (text[end - 1] == '.' || text[end - 1] == ',' ||
                             text[end - 1] == ';' || text[end - 1] == '!' || text[end - 1] == '?')) {
            --end;
        }
        if (end - pos >= 10) {
            return text.substr(pos, end - pos);
        }
    }
    // 2. Check STEAM_0:X:Y or STEAM_1:X:Y
    size_t spos = low.find("steam_0:");
    if (spos == std::string::npos) spos = low.find("steam_1:");
    if (spos != std::string::npos && spos + 11 <= text.size()) {
        size_t p = spos + 8;
        if (text[p] == '0' || text[p] == '1') {
            ++p;
            if (p < text.size() && text[p] == ':') {
                ++p;
                size_t digitStart = p;
                while (p < text.size() && text[p] >= '0' && text[p] <= '9') ++p;
                if (p > digitStart) {
                    outIsSteamId = true;
                    return text.substr(spos, p - spos);
                }
            }
        }
    }
    return {};
}

bool ContainsAnyCi(const std::string& hay, std::initializer_list<const char*> needles) {
    std::string low = hay;
    for (char& c : low) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    for (const char* n : needles) {
        if (low.find(n) != std::string::npos) return true;
    }
    return false;
}

struct NotifyStyleMeta {
    const char* cls;
    const char* tag;
    const char* icon;
};

NotifyStyleMeta ClassifyNotifyKind(const std::string& text) {
    if (ContainsAnyCi(text, {"\xE8\xAD\xA6\xE5\x91\x8A", "\xE5\x8D\xB1\xE9\x99\xA9", "\xE5\xB0\x81\xE9\x94\x81",
                             "\xE7\xA6\x81\xE8\xA8\x80", "\xE5\x8F\x9B\xE5\x8F\x98", "\xE8\xBE\x90\xE5\xB0\x84",
                             "\xE6\xAF\x92", "warn", "alert", "danger", "error", "kick", "ban", "mute", "rogue"})) {
        return {"warn", "WARN", "../icons/haz_rad.tga"};
    }
    if (ContainsAnyCi(text, {"\xE8\xA1\xA5\xE7\xBB\x99", "\xE5\xBC\xB9\xE8\x8D\xAF", "\xE5\x8C\xBB\xE7\x96\x97",
                             "\xE6\xB2\xBB\xE7\x96\x97", "\xE6\x8A\xA4\xE7\x94\xB2", "\xE6\x8B\xBE\xE5\x8F\x96",
                             "\xE5\xA5\x96\xE5\x8A\xB1", "\xE5\x8D\x87\xE7\xBA\xA7", "\xE7\xBB\x8F\xE9\xAA\x8C",
                             "ammo", "supply", "heal", "medkit", "armor", "level", "xp", "bonus"})) {
        return {"loot", "SUP", "../icons/icon_medkit.tga"};
    }
    if (ContainsAnyCi(text, {"\xE9\x98\x9F\xE5\x8F\x8B", "\xE5\xA4\x8D\xE6\xB4\xBB", "\xE5\x8A\xA0\xE5\x85\xA5",
                             "\xE8\xBF\x9E\xE6\x8E\xA5", "\xE7\xA6\xBB\xE5\xBC\x80", "squad", "revive", "join", "team"})) {
        return {"team", "TEAM", "../icons/icon_armor.tga"};
    }
    return {"sys", "SYS", "../icons/isac_diamond.tga"};
}

const char* ClassifyCenterKind(const std::vector<std::string>& lines) {
    std::string joined;
    for (const auto& l : lines) {
        joined += l;
        joined += ' ';
    }
    if (ContainsAnyCi(joined, {"\xE8\xAD\xA6\xE5\x91\x8A", "\xE5\x8D\xB1\xE9\x99\xA9", "\xE5\x8F\x9B\xE5\x8F\x98",
                               "\xE5\xB0\x81\xE9\x94\x81", "\xE5\x80\x92\xE8\xAE\xA1\xE6\x97\xB6", "\xE7\x88\x86\xE7\x82\xB8",
                               "boss", "warn", "alert", "danger", "rogue", "evac", "bomb", "critical"})) {
        return "danger";
    }
    if (ContainsAnyCi(joined, {"\xE9\x9A\xBE\xE5\xBA\xA6", "\xE7\xB3\xBB\xE7\xBB\x9F", "\xE5\x88\x87\xE6\x8D\xA2",
                               "\xE5\x90\x8C\xE6\xAD\xA5", "info", "system", "sync", "difficulty"})) {
        return "info";
    }
    return "";
}

std::string FormatCleanMapName(const char* rawLevel) {
    if (!rawLevel || !rawLevel[0]) return "SECTOR UNKNOWN";
    std::string s(rawLevel);
    size_t slash = s.find_last_of("/\\");
    if (slash != std::string::npos && slash + 1 < s.size()) {
        s = s.substr(slash + 1);
    }
    size_t dot = s.rfind('.');
    if (dot != std::string::npos) {
        s.resize(dot);
    }
    for (char& c : s) {
        if (c == '_') c = ' ';
        else if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }
    if (s.size() > 26) s.resize(26);
    return s.empty() ? "SECTOR" : s;
}

std::string FormatScaleProp(float s) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "scale(%.2f)", s);
    return buf;
}

std::string EscapeRml(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            default: out.push_back(c); break;
        }
    }
    return out;
}

std::string TrimLower(const std::string& s) {
    size_t b = 0;
    while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    size_t e = s.size();
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    std::string out = s.substr(b, e - b);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::array<std::string, 4> ParseSlotKeys(const char* csv) {
    std::array<std::string, 4> keys = {"hp", "ap", "fl", "spd"};
    if (!csv || !*csv) return keys;
    std::string s(csv);
    size_t pos = 0;
    int idx = 0;
    while (pos <= s.size() && idx < 4) {
        size_t comma = s.find(',', pos);
        std::string tok = TrimLower(comma == std::string::npos ? s.substr(pos) : s.substr(pos, comma - pos));
        if (!tok.empty()) {
            keys[static_cast<size_t>(idx)] = tok;
        }
        ++idx;
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    return keys;
}

} // namespace

class UiHost::RendererCallbacks final : public IMetaRendererCallbacks {
public:
    explicit RendererCallbacks(UiHost& host) : host_(host) {}

    void OnBeginRendering(int*, int*, int*, int*) override {}
    void OnRenderFrameStart() override {}
    void OnBeginRenderingPost(int*, int*, int*, int*) override {}
    void OnFreeFrameBuffers() override {}
    void OnGenerateFrameBuffers() override {}
    void OnPreRenderView() override {}
    void OnPreRenderViewPost() override {}
    void OnPostRenderView() override {}
    void OnPostRenderViewPost() override {}

    void OnRenderEndFrame() override {
        host_.RenderFromMetaRenderer();
    }

private:
    UiHost& host_;
};

UiHost& UiHost::Instance() {
    static UiHost instance;
    return instance;
}

void UiHost::Initialize() {
    if (initialized_) return;
    initialized_ = true;

    if (TryBindMetaRenderer()) {
        Log("Attached to MetaHookSv Renderer (IMetaRenderer::OnRenderEndFrame + BlurPass).\n");
    } else {
        Log("MetaHookSv Renderer not detected; using HUD_Redraw OpenGL 3.3 fallback.\n");
    }
}

using CapChatThinkFn = void(__fastcall*)(void* pThis, int edx);
CapChatThinkFn g_origCapChatThink = nullptr;
using CapChatPaintTraverseFn = void(__fastcall*)(void* pThis, int edx, bool forceRepaint, bool allowForce);
CapChatPaintTraverseFn g_origCapChatPaintTraverse = nullptr;

void __fastcall Hook_CapChatThink(void* pThis, int edx) {
    if (g_origCapChatThink) {
        g_origCapChatThink(pThis, edx);
    }
    UiHost::Instance().AfterCapChatThink(pThis);
}

void __fastcall Hook_CapChatPaintTraverse(void* pThis, int edx, bool forceRepaint, bool allowForce) {
    if (!UiHost::Instance().BeforeCapChatPaintTraverse(pThis)) {
        return; // Suppress CaptionMod's chat dialog painting completely while not typing
    }
    if (g_origCapChatPaintTraverse) {
        g_origCapChatPaintTraverse(pThis, edx, forceRepaint, allowForce);
    }
}

void UiHost::Shutdown() {
    if (!initialized_) return;

    ReleaseScoreboardMouse();
    CloseScoreboardContext();
    ScoreboardTracker::Instance().ClearGlTextures();
    UnhookChatWheel();
    lastNpWpnSwitchStamp_ = -100.0;

    // NOTE: Do NOT call RestoreCaptionModChatPanel() during process shutdown!
    // During HUD_Shutdown / ExitGame, VGUI2 / CaptionMod's CChatDialog VPANEL may already be torn down,
    // and touching it triggers a hw.dll / vgui2 assert crash (svencoop_assert_*.mdmp).
    // Only unhook CaptionMod methods if CaptionMod.dll is still resident in memory.
    const bool captionLoaded = (GetModuleHandleA("CaptionMod.dll") != nullptr);
    if (capChatThinkHook_ && captionLoaded && g_pMetaHookAPI && g_pMetaHookAPI->UnHook) {
        g_pMetaHookAPI->UnHook(static_cast<hook_t*>(capChatThinkHook_));
    }
    capChatThinkHook_ = nullptr;
    g_origCapChatThink = nullptr;
    if (capChatPaintHook_ && captionLoaded && g_pMetaHookAPI && g_pMetaHookAPI->UnHook) {
        g_pMetaHookAPI->UnHook(static_cast<hook_t*>(capChatPaintHook_));
    }
    capChatPaintHook_ = nullptr;
    g_origCapChatPaintTraverse = nullptr;
    capChatDialog_ = 0;
    capChatHistory_ = 0;
    capChatInputLine_ = 0;
    capChatClient_ = nullptr;
    vguiPanel_ = nullptr;
    vguiInput_ = nullptr;
    capChatTyping_ = false;
    capChatHiddenHistory_ = false;
    capOrigDlg_ = {};
    capOrigHist_ = {};
    capOrigLine_ = {};
    capOrigPrompt_ = {};
    capOrigInput_ = {};

    UnbindMetaRenderer();
    UnloadDocuments();

    if (context_) {
        Rml::RemoveContext(context_->GetName());
        context_ = nullptr;
    }

    if (rmlReady_) {
        Rml::Shutdown();
        rmlReady_ = false;
    }
    ownedFontBuffers_.clear();

    const bool hasGlCtx = (wglGetCurrentContext() != nullptr);
    if (renderInterface_) {
        if (hasGlCtx) {
            WeaponIconCache::Instance().Clear(renderInterface_->GetGl());
            renderInterface_->Shutdown();
        }
        renderInterface_.reset();
    }
    if (tacticalOverlay_) {
        if (hasGlCtx) tacticalOverlay_->Shutdown();
        tacticalOverlay_.reset();
    }
    if (worldHudRenderer_) {
        if (hasGlCtx) worldHudRenderer_->Shutdown();
        worldHudRenderer_.reset();
    }
    if (minimapRenderer_) {
        if (hasGlCtx) minimapRenderer_->Shutdown();
        minimapRenderer_.reset();
    }
    fileInterface_.reset();
    systemInterface_.reset();

    initialized_ = false;
}

void UiHost::OnMapChange() {
    ReleaseTextMenuMouse();
    ReleaseScoreboardMouse();
    CloseScoreboardContext();
    if (minimapRenderer_) {
        minimapRenderer_->Reset();
    }
    // Use non-empty sentinel "\x01" so the very next Update*Dom() is GUARANTEED to push SetInnerRML("")
    // instead of skipping on ("" != "") and leaving frozen old-map DOM elements (like ghost Squad bars)!
    static const std::string kForceClearSentinel("\x01");
    lastHevHazardsRml_ = kForceClearSentinel;
    lastEccoRml_ = kForceClearSentinel;
    lastPickupRml_ = kForceClearSentinel;
    lastIsacRml_ = kForceClearSentinel;
    lastRadarInfoRml_ = kForceClearSentinel;
    lastAuxRml_ = kForceClearSentinel;
    lastWidgetsRml_ = kForceClearSentinel;
    lastWpnTelRml_ = kForceClearSentinel;
    lastFiremodeRml_ = kForceClearSentinel;
    lastSquadRml_ = kForceClearSentinel;
    for (auto& sa : squadAnim_) sa = SquadAnimSlot{};
    squadAppear_ = 0.0f;
    squadWasShown_ = false;
    lastSquadDomAt_ = -100.0;
    lastSquadCount_ = 0;
    prevVitalsWeaponId_ = -1;
    prevVitalsClip_ = -1;
    prevVitalsAlt_ = -1;
    prevVitalsHealth_ = -1;
    prevVitalsArmor_ = -1;
    localDiedAt_ = -100.0;
    lastLootBadgesRml_ = kForceClearSentinel;
    lastLootTagRml_ = kForceClearSentinel;
    ammoPulseAt_ = -100.0;
    ammoPulseIsReload_ = false;
    altPulseAt_ = -100.0;
    altPulseIsReload_ = false;
    armorBreakFlashAt_ = -100.0;
    hpFlashAt_ = -100.0;
    hpFlashDir_ = 0;
    apFlashAt_ = -100.0;
    apFlashDir_ = 0;
    lastCreditsRml_ = kForceClearSentinel;
    lastAmmoIconRml_ = kForceClearSentinel;
    lastAmmo2IconRml_ = kForceClearSentinel;
    lastAmmo2ResIconRml_ = kForceClearSentinel;
    lastCenterRml_ = kForceClearSentinel;
    lastTextMenuRml_ = kForceClearSentinel;
    lastVoteRml_ = kForceClearSentinel;
    lastDownedSpecRml_ = kForceClearSentinel;
    lastChatRml_ = kForceClearSentinel;
    lastChatCtxRml_ = kForceClearSentinel;
    chatVisLines_.clear();
    ClearChatSelection();
    CloseChatContextMenu();
    lastScoreboardRml_ = kForceClearSentinel;
    sbAnim_ = 0.0f;
    sbWasVisible_ = false;
    sbCtxOpenAt_ = -100.0;
    lastTargetSideRml_ = kForceClearSentinel;
    lastWselGridVer_ = 0;
    lastWselSelVer_ = 0;
    lastWselHighlightIdx_ = -1;
    lastWselFootPos_.clear();
    if (wpnselDoc_ && wpnselDoc_->IsVisible()) {
        wpnselDoc_->Hide();
    }
    for (auto& s : lastTm3dRml_) s = kForceClearSentinel;
    for (auto& s : lastMobNameRml_) s = kForceClearSentinel;
    for (bool& v : tm3dVisible_) v = false;
    for (bool& v : mobNameVisible_) v = false;

    if (overlayDoc_) {
        static constexpr const char* kClearIds[] = {
            "squad-slot", "credits-slot", "boss-slot", "hit-slot", "aux-slot", "widgets-slot",
            "weapon-telemetry-slot", "isac-banner-slot", "xp-slot",
            "center-print-slot", "textmenu-slot", "firemode-slot",
            "pickup-slot", "downed-spec-slot", "loot-badges-slot", "loot-tag-slot", "scoreboard-slot"
        };
        for (const char* id : kClearIds) {
            if (Rml::Element* el = overlayDoc_->GetElementById(id)) {
                el->SetInnerRML("");
            }
        }
        for (int i = 0; i < 16; ++i) {
            char idBuf[16];
            std::snprintf(idBuf, sizeof(idBuf), "tm3d-%d", i);
            if (Rml::Element* el = overlayDoc_->GetElementById(idBuf)) {
                el->SetClass("hidden", true);
                el->SetInnerRML("");
            }
        }
        for (int i = 0; i < 8; ++i) {
            char idBuf[16];
            std::snprintf(idBuf, sizeof(idBuf), "mobname-%d", i);
            if (Rml::Element* el = overlayDoc_->GetElementById(idBuf)) {
                el->SetClass("hidden", true);
                el->SetInnerRML("");
            }
        }
    }
    if (vitalsDoc_) {
        if (Rml::Element* el = vitalsDoc_->GetElementById("hev-hazards")) {
            el->SetInnerRML("");
        }
        if (Rml::Element* el = vitalsDoc_->GetElementById("ecco-badges")) {
            el->SetInnerRML("");
        }
        if (Rml::Element* el = vitalsDoc_->GetElementById("vitals-credits")) {
            el->SetInnerRML("");
        }
    }
}

void UiHost::OnVidInit() {
    motion_.Reset();
    anchorInitialized_ = false;
    lastRadarRangeRml_ = "\x01";
    OnMapChange();
    if (!usingMetaRenderer_) {
        TryBindMetaRenderer();
    }
}

void UiHost::RequestReload() {
    reloadPending_ = true;
}

bool UiHost::TryBindMetaRenderer() {
    if (metaRenderer_) return true;

    HMODULE hRenderer = GetModuleHandleA("Renderer.dll");
    if (!hRenderer) {
        return false;
    }

    CreateInterfaceFn factory = Sys_GetFactory(reinterpret_cast<HINTERFACEMODULE>(hRenderer));
    if (!factory) {
        return false;
    }

    auto* renderer = static_cast<IMetaRenderer*>(factory(METARENDERER_INTERFACE_VERSION, nullptr));
    if (!renderer) {
        Log("Renderer.dll found, but %s interface is unavailable.\n", METARENDERER_INTERFACE_VERSION);
        return false;
    }

    rendererCallbacks_ = std::make_unique<RendererCallbacks>(*this);
    renderer->RegisterRenderCallbacks(rendererCallbacks_.get());
    metaRenderer_ = renderer;
    usingMetaRenderer_ = true;
    return true;
}

void UiHost::UnbindMetaRenderer() {
    if (metaRenderer_ && rendererCallbacks_ && GetModuleHandleA("Renderer.dll") != nullptr) {
        metaRenderer_->UnregisterRenderCallbacks(rendererCallbacks_.get());
    }
    rendererCallbacks_.reset();
    metaRenderer_ = nullptr;
    gameUI_ = nullptr;
    vguiInput_ = nullptr;
    vguiPanel_ = nullptr;
    usingMetaRenderer_ = false;
}

void UiHost::OnChatInputPositionQueried(int* x, int* y) {
    const auto& hs = GetHudState();
    lastChatInputQueryAt_ = hs.elapsedTime;
    if (!IsChatEnabled() || !x || !y) return;

    const float w = static_cast<float>((std::max)(hs.screenWidth, 640));
    const float h = static_cast<float>((std::max)(hs.screenHeight, 480));
    const float dpi = std::clamp(h / 1080.0f, 0.65f, 2.5f);
    const float sc = GetChatScale();
    const float slotLeftPx = (GetChatXPercent() * 0.01f) * w;
    const float slotBottomPx = (GetChatYPercent() * 0.01f) * h;

    // Align native engine messagemode ("say : ...") text cleanly inside #chat-input-slot!
    int anchorX = static_cast<int>(std::lround(slotLeftPx + 10.0f * sc * dpi));
    int anchorY = static_cast<int>(std::lround(slotBottomPx - 41.0f * sc * dpi));
    *x = std::clamp(anchorX, 4, (std::max)(4, hs.screenWidth - 160));
    *y = std::clamp(anchorY, 4, (std::max)(4, hs.screenHeight - 28));
    chatInputAnchorX_ = *x;
    chatInputAnchorY_ = *y;
    hasChatInputAnchor_ = true;
}

void UiHost::SnapshotCaptionModChatBounds() {
    if (!vguiPanel_ || capChatDialog_ == 0) return;

    if (!capOrigDlg_.valid) {
        int x = 0, y = 0, w = 0, h = 0;
        vguiPanel_->GetPos(capChatDialog_, x, y);
        vguiPanel_->GetSize(capChatDialog_, w, h);
        if (w > 48 && h > 48) {
            capOrigDlg_ = {true, x, y, w, h};
            vguiPanel_->GetMinimumSize(capChatDialog_, capOrigDlgMinW_, capOrigDlgMinH_);
        }
    }
    if (capChatHistory_ && !capOrigHist_.valid) {
        int x = 0, y = 0, w = 0, h = 0;
        vguiPanel_->GetPos(capChatHistory_, x, y);
        vguiPanel_->GetSize(capChatHistory_, w, h);
        if (w > 48 && h > 24) {
            capOrigHist_ = {true, x, y, w, h};
        }
    }
    if (capChatInputLine_ && !capOrigLine_.valid) {
        int x = 0, y = 0, w = 0, h = 0;
        vguiPanel_->GetPos(capChatInputLine_, x, y);
        vguiPanel_->GetSize(capChatInputLine_, w, h);
        if (w > 48 && h > 8) {
            capOrigLine_ = {true, x, y, w, h};
        }
    }
    if (capChatInputLine_ && (!capOrigPrompt_.valid || !capOrigInput_.valid)) {
        const int inCount = vguiPanel_->GetChildCount(capChatInputLine_);
        for (int i = 0; i < inCount; ++i) {
            vgui::VPANEL sub = vguiPanel_->GetChild(capChatInputLine_, i);
            if (!sub) continue;
            const char* nm = vguiPanel_->GetName(sub);
            if (!nm || !*nm) continue;
            std::string lo = TrimLower(nm);
            int x = 0, y = 0, w = 0, h = 0;
            vguiPanel_->GetPos(sub, x, y);
            vguiPanel_->GetSize(sub, w, h);
            if (lo == "chatinputprompt" && !capOrigPrompt_.valid && w > 4 && h > 4) {
                capOrigPrompt_ = {true, x, y, w, h};
            } else if (lo == "chatinput" && !capOrigInput_.valid && w > 24 && h > 4) {
                capOrigInput_ = {true, x, y, w, h};
            }
        }
    }
}

void UiHost::RestoreCaptionModChatPanel() {
    if (!capChatHiddenHistory_ || !vguiPanel_ || capChatDialog_ == 0) {
        return;
    }
    if (!GetModuleHandleA("vgui2.dll") || !GetModuleHandleA("CaptionMod.dll")) {
        capChatHiddenHistory_ = false;
        capChatTyping_ = false;
        capChatDialog_ = 0;
        capChatHistory_ = 0;
        capChatInputLine_ = 0;
        capChatClient_ = nullptr;
        vguiPanel_ = nullptr;
        vguiInput_ = nullptr;
        return;
    }
    capChatHiddenHistory_ = false;
    capChatTyping_ = false;

    // Re-locate children in case panel handles refreshed
    capChatHistory_ = 0;
    capChatInputLine_ = 0;
    const int childCount = vguiPanel_->GetChildCount(capChatDialog_);
    for (int i = 0; i < childCount; ++i) {
        vgui::VPANEL ch = vguiPanel_->GetChild(capChatDialog_, i);
        if (!ch) continue;
        const char* nm = vguiPanel_->GetName(ch);
        if (!nm || !*nm) continue;
        std::string lo = TrimLower(nm);
        if (lo == "chathistory") capChatHistory_ = ch;
        else if (lo == "chatinputline") capChatInputLine_ = ch;
    }

    if (capOrigDlg_.valid) {
        vguiPanel_->SetMinimumSize(capChatDialog_, capOrigDlgMinW_, capOrigDlgMinH_);
        vguiPanel_->SetPos(capChatDialog_, capOrigDlg_.x, capOrigDlg_.y);
        vguiPanel_->SetSize(capChatDialog_, capOrigDlg_.w, capOrigDlg_.h);
    } else {
        // Fallback SourceChat geometry if dialog was hooked after already minimized
        int surfW = (std::max)(640, GetHudState().screenWidth);
        int surfH = (std::max)(480, GetHudState().screenHeight);
        if (vgui::VPANEL parentVp = vguiPanel_->GetParent(capChatDialog_)) {
            int pw = 0, ph = 0;
            vguiPanel_->GetSize(parentVp, pw, ph);
            if (pw >= 320 && ph >= 240) { surfW = pw; surfH = ph; }
        }
        int fw = std::clamp(static_cast<int>(surfW * 0.42f), 320, 640);
        int fh = std::clamp(static_cast<int>(surfH * 0.28f), 160, 320);
        int fx = static_cast<int>(surfW * 0.02f);
        int fy = (std::max)(16, surfH - fh - static_cast<int>(surfH * 0.14f));
        vguiPanel_->SetMinimumSize(capChatDialog_, 160, 80);
        vguiPanel_->SetPos(capChatDialog_, fx, fy);
        vguiPanel_->SetSize(capChatDialog_, fw, fh);
    }

    if (capChatHistory_) {
        vguiPanel_->SetVisible(capChatHistory_, true);
        vguiPanel_->SetMouseInputEnabled(capChatHistory_, true);
        if (capOrigHist_.valid) {
            vguiPanel_->SetPos(capChatHistory_, capOrigHist_.x, capOrigHist_.y);
            vguiPanel_->SetSize(capChatHistory_, capOrigHist_.w, capOrigHist_.h);
        }
    }
    if (capChatInputLine_) {
        if (capOrigLine_.valid) {
            vguiPanel_->SetPos(capChatInputLine_, capOrigLine_.x, capOrigLine_.y);
            vguiPanel_->SetSize(capChatInputLine_, capOrigLine_.w, capOrigLine_.h);
        }
        const int inCount = vguiPanel_->GetChildCount(capChatInputLine_);
        for (int i = 0; i < inCount; ++i) {
            vgui::VPANEL sub = vguiPanel_->GetChild(capChatInputLine_, i);
            if (!sub) continue;
            const char* nm = vguiPanel_->GetName(sub);
            if (!nm || !*nm) continue;
            std::string lo = TrimLower(nm);
            if (lo == "chatinputprompt" && capOrigPrompt_.valid) {
                vguiPanel_->SetPos(sub, capOrigPrompt_.x, capOrigPrompt_.y);
                vguiPanel_->SetSize(sub, capOrigPrompt_.w, capOrigPrompt_.h);
            } else if (lo == "chatinput" && capOrigInput_.valid) {
                vguiPanel_->SetPos(sub, capOrigInput_.x, capOrigInput_.y);
                vguiPanel_->SetSize(sub, capOrigInput_.w, capOrigInput_.h);
            }
        }
    }

    vguiPanel_->PerformApplySchemeSettings(capChatDialog_);
    vguiPanel_->Solve(capChatDialog_);
}

void UiHost::AfterCapChatThink(void* clientPtr) {
    if (!vguiPanel_ || capChatDialog_ == 0 || clientPtr != capChatClient_) {
        return;
    }
    if (!IsChatEnabled()) {
        // VGUI2 calls CCSChatDialog::Think every frame even when sdiv_enable=0 skips RenderFrame();
        // immediately restore original CaptionMod SourceChat bounds & visibility here!
        RestoreCaptionModChatPanel();
        return;
    }
    if (capChatHistory_) {
        vguiPanel_->SetVisible(capChatHistory_, false);
        vguiPanel_->SetMouseInputEnabled(capChatHistory_, false);
        vguiPanel_->SetSize(capChatHistory_, 0, 0);
        capChatHiddenHistory_ = true;
    }
    if (!capChatTyping_ || !capChatInputLine_) {
        vguiPanel_->SetMinimumSize(capChatDialog_, 1, 1);
        vguiPanel_->SetSize(capChatDialog_, 1, 1);
        capChatHiddenHistory_ = true;
        return;
    }

    // Runs IMMEDIATELY AFTER CCSChatDialog::OnThink() and BEFORE Surface::PushMakeCurrent() / PaintTraverse()!
    // Guarantees VGUI2 computes both origin AND clip rect from #chat-input-slot with ZERO clipping and ZERO grey box!
    vguiPanel_->SetMinimumSize(capChatDialog_, 1, 1);
    vguiPanel_->SetPos(capChatDialog_, capTargetX_, capTargetY_);
    vguiPanel_->SetSize(capChatDialog_, capTargetW_, capTargetH_);
    vguiPanel_->SetPos(capChatInputLine_, 0, 0);
    vguiPanel_->SetSize(capChatInputLine_, capTargetW_, capTargetH_);

    const int inCount = vguiPanel_->GetChildCount(capChatInputLine_);
    for (int i = 0; i < inCount; ++i) {
        vgui::VPANEL sub = vguiPanel_->GetChild(capChatInputLine_, i);
        if (!sub) continue;
        const char* nm = vguiPanel_->GetName(sub);
        if (!nm || !*nm) continue;
        std::string lo = TrimLower(nm);
        if (lo == "chatinputprompt") {
            vguiPanel_->SetPos(sub, 2, 0);
            vguiPanel_->SetSize(sub, capPromptW_, capTargetH_);
        } else if (lo == "chatinput") {
            vguiPanel_->SetPos(sub, capPromptW_ + 4, 0);
            vguiPanel_->SetSize(sub, (std::max)(60, capTargetW_ - capPromptW_ - 6), capTargetH_);
        }
    }
    vguiPanel_->Solve(capChatDialog_);
}

bool UiHost::BeforeCapChatPaintTraverse(void* clientPtr) {
    if (!IsChatEnabled() || !vguiPanel_ || capChatDialog_ == 0 || clientPtr != capChatClient_) {
        return true;
    }
    return capChatTyping_ && (capChatInputLine_ != 0);
}

void UiHost::SyncCaptionModChatPanel(int viewportWidth, int viewportHeight) {
    if (!vguiInput_ || !vguiPanel_) {
        (void)IsChatInputOpen();
    }
    if (!vguiInput_ || !vguiPanel_ || viewportWidth <= 0 || viewportHeight <= 0) {
        capChatTyping_ = false;
        return;
    }

    // Detect CaptionMod.dll's VGUI2 CChatDialog via focused "ChatInput" -> "ChatInputLine" -> parent ("chat")
    vgui::VPANEL focus = vguiInput_->GetFocus();
    bool capTypingNow = false;
    if (focus && vguiPanel_->IsVisible(focus)) {
        vgui::VPANEL cur = focus;
        for (int depth = 0; depth < 6 && cur != 0; ++depth) {
            const char* nm = vguiPanel_->GetName(cur);
            if (nm && *nm) {
                std::string lo = TrimLower(nm);
                if (lo == "chatinputline") {
                    vgui::VPANEL parent = vguiPanel_->GetParent(cur);
                    if (parent != 0) {
                        capChatDialog_ = parent;
                        capTypingNow = true;
                        break;
                    }
                } else if (lo == "chat" || lo == "chatdialog" || lo == "hudchat") {
                    capChatDialog_ = cur;
                    capTypingNow = true;
                    break;
                }
            }
            cur = vguiPanel_->GetParent(cur);
        }
    }

    capChatTyping_ = capTypingNow;
    if (capChatDialog_ == 0) {
        return;
    }

    // Install lightweight VFT hooks on CCSChatDialog's IClientPanel::Think (index 1) & PaintTraverse (index 3)
    // so we snap CChatDialog to #chat-input-slot RIGHT AFTER OnThink() and BEFORE Surface::PushMakeCurrent()!
    if (!capChatThinkHook_ && g_pMetaHookAPI && g_pMetaHookAPI->VFTHook) {
        if (void* clientPtr = reinterpret_cast<void*>(vguiPanel_->Client(capChatDialog_))) {
            capChatClient_ = clientPtr;
            capChatThinkHook_ = g_pMetaHookAPI->VFTHook(
                clientPtr, 0, 1,
                reinterpret_cast<void*>(Hook_CapChatThink),
                reinterpret_cast<void**>(&g_origCapChatThink));
            capChatPaintHook_ = g_pMetaHookAPI->VFTHook(
                clientPtr, 0, 3,
                reinterpret_cast<void*>(Hook_CapChatPaintTraverse),
                reinterpret_cast<void**>(&g_origCapChatPaintTraverse));
            if (capChatThinkHook_) {
                Log("Hooked CaptionMod CChatDialog::Think + PaintTraverse for zero-clip Division 2 input docking.\n");
            }
        }
    }

    // Locate ChatHistory and ChatInputLine children of CaptionMod's CChatDialog
    capChatHistory_ = 0;
    capChatInputLine_ = 0;
    const int childCount = vguiPanel_->GetChildCount(capChatDialog_);
    for (int i = 0; i < childCount; ++i) {
        vgui::VPANEL ch = vguiPanel_->GetChild(capChatDialog_, i);
        if (!ch) continue;
        const char* nm = vguiPanel_->GetName(ch);
        if (!nm || !*nm) continue;
        std::string lo = TrimLower(nm);
        if (lo == "chathistory") capChatHistory_ = ch;
        else if (lo == "chatinputline") capChatInputLine_ = ch;
    }

    if (!IsChatEnabled()) {
        RestoreCaptionModChatPanel();
        return;
    }

    // Capture CaptionMod SourceChat's original geometry ONCE before our first shrink/reposition!
    SnapshotCaptionModChatBounds();

    if (capChatHistory_) {
        if (vguiPanel_->IsVisible(capChatHistory_)) {
            vguiPanel_->SetVisible(capChatHistory_, false);
        }
        vguiPanel_->SetMouseInputEnabled(capChatHistory_, false);
        vguiPanel_->SetSize(capChatHistory_, 0, 0);
        capChatHiddenHistory_ = true;
    }

    if (capTypingNow && capChatInputLine_) {
        int surfW = viewportWidth;
        int surfH = viewportHeight;
        if (vgui::VPANEL parentVp = vguiPanel_->GetParent(capChatDialog_)) {
            int pw = 0, ph = 0;
            vguiPanel_->GetSize(parentVp, pw, ph);
            if (pw >= 320 && ph >= 240) {
                surfW = pw;
                surfH = ph;
            }
        }
        const float w = static_cast<float>(surfW);
        const float h = static_cast<float>(surfH);
        const float dpi = std::clamp(h / 1080.0f, 0.65f, 2.5f);
        const float sc = GetChatScale();
        const float chatW = GetChatWidthDp();

        const float slotLeftPx = (GetChatXPercent() * 0.01f) * w;
        const float slotBottomPx = (GetChatYPercent() * 0.01f) * h;

        int bx = static_cast<int>(std::lround(slotLeftPx + 2.0f * sc * dpi));
        int bw = (std::max)(120, static_cast<int>(std::lround((chatW - 65.0f) * sc * dpi)));
        int bh = (std::max)(22, static_cast<int>(std::lround(26.0f * sc * dpi)));
        int by = static_cast<int>(std::lround(slotBottomPx - (17.0f + 27.0f) * sc * dpi));

        capTargetX_ = std::clamp(bx, 2, (std::max)(2, surfW - bw - 2));
        capTargetY_ = std::clamp(by, 2, (std::max)(2, surfH - bh - 2));
        capTargetW_ = bw;
        capTargetH_ = bh;
        capPromptW_ = (std::max)(38, static_cast<int>(std::lround(44.0f * sc * dpi)));
    }
}

void UiHost::TriggerChatHistoryPeek(double now) {
    chatInspectUntil_ = now + 4.5;
}

bool UiHost::IsChatInputOpen() {
    if ((GetHudState().elapsedTime - lastChatInputQueryAt_) <= 0.14) {
        return true;
    }
    if (!vguiInput_ || !vguiPanel_) {
        if (HMODULE hVgui = GetModuleHandleA("vgui2.dll")) {
            if (CreateInterfaceFn factory = Sys_GetFactory(reinterpret_cast<HINTERFACEMODULE>(hVgui))) {
                if (!vguiInput_) {
                    vguiInput_ = static_cast<vgui::IInput*>(factory(VGUI_INPUT_INTERFACE_VERSION, nullptr));
                }
                if (!vguiPanel_) {
                    vguiPanel_ = static_cast<vgui::IPanel*>(factory(VGUI_PANEL_INTERFACE_VERSION, nullptr));
                }
            }
        }
    }
    if (!vguiInput_ || !vguiPanel_) {
        return false;
    }

    vgui::VPANEL focus = vguiInput_->GetFocus();
    if (!focus || !vguiPanel_->IsVisible(focus)) {
        return false;
    }

    vgui::VPANEL cur = focus;
    for (int depth = 0; depth < 5 && cur != 0; ++depth) {
        const char* name = vguiPanel_->GetName(cur);
        if (name && *name) {
            std::string lower = TrimLower(name);
            if (lower.find("chat") != std::string::npos) {
                return true;
            }
        }
        cur = vguiPanel_->GetParent(cur);
    }
    return false;
}

bool UiHost::IsHudVisibleNow() {
    const auto& state = GetHudState();
    const bool sbVisible = ScoreboardTracker::Instance().IsVisible();
    bool inActiveGame = state.inGame && (!state.intermission || sbVisible);

    if (inActiveGame && g_engfuncs.pfnGetLevelName) {
        const char* level = g_engfuncs.pfnGetLevelName();
        if (!level || level[0] == '\0') {
            inActiveGame = false;
        }
    }

    if (!gameUI_) {
        if (HMODULE hGameUI = GetModuleHandleA("GameUI.dll")) {
            if (CreateInterfaceFn factory = Sys_GetFactory(reinterpret_cast<HINTERFACEMODULE>(hGameUI))) {
                gameUI_ = static_cast<IGameUI*>(factory(GAMEUI_INTERFACE_VERSION, nullptr));
                if (gameUI_) {
                    Log("Bound GameUI (%s) for ESC menu visibility detection.\n", GAMEUI_INTERFACE_VERSION);
                }
            }
        }
    }
    if (gameUI_ && gameUI_->IsGameUIActive()) {
        inActiveGame = false;
    }

    if (!inActiveGame) {
        wasHudVisible_ = false;
        vitalsAppear_ = 0.0f;
        if (ScoreboardTracker::Instance().IsPointerMode()) {
            ScoreboardTracker::Instance().CloseAll();
            ReleaseScoreboardMouse();
            CloseScoreboardContext();
        }
        if (ConfigMenu::Instance().IsOpen()) {
            ConfigMenu::Instance().Close();
        }
        return false;
    }

    if (!IsPluginEnabled() && !ConfigMenu::Instance().IsOpen()) {
        RestoreCaptionModChatPanel();
        wasHudVisible_ = false;
        vitalsAppear_ = 0.0f;
        return false;
    }

    return true;
}

bool UiHost::EnsureRmlInitialized() {
    if (rmlReady_) return true;
    if (!wglGetCurrentContext()) return false;

    systemInterface_ = std::make_unique<RmlSystemInterface>();
    fileInterface_ = std::make_unique<RmlFileInterface>(GetAssetRootDir());
    renderInterface_ = std::make_unique<RmlRenderInterface>();

    if (!renderInterface_->Initialize()) {
        renderInterface_.reset();
        return false;
    }

    tacticalOverlay_ = std::make_unique<TacticalOverlay>();
    tacticalOverlay_->Initialize();

    worldHudRenderer_ = std::make_unique<WorldHudRenderer>();
    worldHudRenderer_->Initialize();

    minimapRenderer_ = std::make_unique<MinimapRenderer>();
    minimapRenderer_->Initialize();

    Rml::SetSystemInterface(systemInterface_.get());
    Rml::SetFileInterface(fileInterface_.get());
    Rml::SetRenderInterface(renderInterface_.get());

    if (!Rml::Initialise()) {
        Log("Rml::Initialise() failed.\n");
        return false;
    }
    rmlReady_ = true;

    LoadFonts();

    auto& state = GetHudState();
    context_ = Rml::CreateContext("sven_division", Rml::Vector2i(state.screenWidth, state.screenHeight));
    if (!context_) {
        Log("Rml::CreateContext() failed.\n");
        return false;
    }

    SetupDataModel();
    LoadDocuments();
    return true;
}

void UiHost::LoadFonts() {
    namespace fs = std::filesystem;

    auto loadFontAsFamily = [this](const fs::path& filePath, const char* family,
                                   Rml::Style::FontWeight weight, bool fallbackFace) -> bool {
        std::error_code ec;
        if (!fs::exists(filePath, ec) || !fs::is_regular_file(filePath, ec)) {
            return false;
        }
        std::ifstream ifs(filePath, std::ios::binary | std::ios::ate);
        if (!ifs.is_open()) return false;
        std::streamsize sz = ifs.tellg();
        if (sz <= 0) return false;
        ifs.seekg(0, std::ios::beg);
        auto buf = std::make_unique<std::vector<Rml::byte>>(static_cast<size_t>(sz));
        if (!ifs.read(reinterpret_cast<char*>(buf->data()), sz)) return false;

        Rml::Span<const Rml::byte> span(buf->data(), buf->size());
        if (!Rml::LoadFontFace(span, family, Rml::Style::FontStyle::Normal, weight, fallbackFace)) {
            return false;
        }
        ownedFontBuffers_.push_back(std::move(buf));
        Log("Loaded font as '%s' (w=%d): %s\n", family, static_cast<int>(weight), filePath.string().c_str());
        return true;
    };

    // 1. Open-source Division 2-style tactical font: Rajdhani (SIL OFL 1.1: 400 / 500 / 600 / 700)
    // Loaded via memory span with explicit family + weight so all weights resolve deterministically.
    fs::path customFontsDir = fs::path(GetAssetRootDir()) / "fonts";
    bool rajdhaniLoaded = false;
    rajdhaniLoaded |= loadFontAsFamily(customFontsDir / "Rajdhani-Regular.ttf", "Rajdhani", Rml::Style::FontWeight::Normal, false);
    rajdhaniLoaded |= loadFontAsFamily(customFontsDir / "Rajdhani-Medium.ttf", "Rajdhani", static_cast<Rml::Style::FontWeight>(500), false);
    rajdhaniLoaded |= loadFontAsFamily(customFontsDir / "Rajdhani-SemiBold.ttf", "Rajdhani", static_cast<Rml::Style::FontWeight>(600), false);
    rajdhaniLoaded |= loadFontAsFamily(customFontsDir / "Rajdhani-Bold.ttf", "Rajdhani", Rml::Style::FontWeight::Bold, false);

    // Load any additional custom fonts dropped into fonts/
    if (fs::exists(customFontsDir) && fs::is_directory(customFontsDir)) {
        for (const auto& entry : fs::directory_iterator(customFontsDir)) {
            if (!entry.is_regular_file()) continue;
            auto fname = entry.path().filename().string();
            auto lowerName = TrimLower(fname);
            if (lowerName.rfind("rajdhani", 0) == 0) continue;
            auto ext = TrimLower(entry.path().extension().string());
            if (ext == ".ttf" || ext == ".otf" || ext == ".ttc") {
                Rml::LoadFontFace(entry.path().string());
            }
        }
    }

    // 2. Seamless Windows Segoe UI fallback if Rajdhani font files are missing
    if (!rajdhaniLoaded) {
        bool fallbackOk = false;
        fallbackOk |= loadFontAsFamily("C:/Windows/Fonts/segoeui.ttf", "Rajdhani", Rml::Style::FontWeight::Normal, false);
        fallbackOk |= loadFontAsFamily("C:/Windows/Fonts/seguisb.ttf", "Rajdhani", static_cast<Rml::Style::FontWeight>(600), false);
        fallbackOk |= loadFontAsFamily("C:/Windows/Fonts/segoeuib.ttf", "Rajdhani", Rml::Style::FontWeight::Bold, false);
        if (!fallbackOk) {
            loadFontAsFamily("C:/Windows/Fonts/arial.ttf", "Rajdhani", Rml::Style::FontWeight::Normal, false);
        }
    }

    // 3. CJK fallback fonts (Regular + Bold Microsoft YaHei so Chinese text matches Rajdhani weights)
    bool cjkLoaded = false;
    if (fs::exists("C:/Windows/Fonts/msyh.ttc") && Rml::LoadFontFace("C:/Windows/Fonts/msyh.ttc", true)) {
        Log("Loaded CJK fallback font: C:/Windows/Fonts/msyh.ttc\n");
        cjkLoaded = true;
    }
    if (fs::exists("C:/Windows/Fonts/msyhbd.ttc") && Rml::LoadFontFace("C:/Windows/Fonts/msyhbd.ttc", true)) {
        Log("Loaded CJK bold fallback font: C:/Windows/Fonts/msyhbd.ttc\n");
        cjkLoaded = true;
    }
    if (!cjkLoaded) {
        if (!loadFontAsFamily("C:/Windows/Fonts/simhei.ttf", "Microsoft YaHei", Rml::Style::FontWeight::Normal, true)) {
            if (!loadFontAsFamily("C:/Windows/Fonts/segoeui.ttf", "Microsoft YaHei", Rml::Style::FontWeight::Normal, false)) {
                loadFontAsFamily("C:/Windows/Fonts/arial.ttf", "Microsoft YaHei", Rml::Style::FontWeight::Normal, false);
            }
        }
    }
}

bool UiHost::SetupDataModel() {
    if (!context_) return false;

    Rml::DataModelConstructor constructor = context_->CreateDataModel("vitals");
    if (!constructor) {
        Log("Failed to create RmlUi 'vitals' data model.\n");
        return false;
    }

    if (auto slotHandle = constructor.RegisterStruct<TacSlotVm>()) {
        slotHandle.RegisterMember("tag", &TacSlotVm::tag);
        slotHandle.RegisterMember("value", &TacSlotVm::value);
        slotHandle.RegisterMember("accent", &TacSlotVm::accent);
    }

    constructor.Bind("health_pct", &dmHealthPct_);
    constructor.Bind("over_health_pct", &dmOverHealthPct_);
    constructor.Bind("trail_pct", &dmTrailPct_);
    constructor.Bind("warn_health", &dmWarnHealth_);
    constructor.Bind("low_health", &dmLowHealth_);
    constructor.Bind("has_over_health", &dmHasOverHealth_);
    constructor.Bind("over_health_text", &dmOverHealthText_);

    constructor.Bind("has_armor", &dmHasArmor_);
    constructor.Bind("has_over_armor", &dmHasOverArmor_);
    constructor.Bind("over_armor_text", &dmOverArmorText_);

    constructor.Bind("weapon_name", &dmWeaponName_);
    constructor.Bind("clip_text", &dmClipText_);
    constructor.Bind("reserve_text", &dmReserveText_);
    constructor.Bind("clip_pct", &dmClipPct_);
    constructor.Bind("low_ammo", &dmLowAmmo_);
    constructor.Bind("has_ammo_icon", &dmHasAmmoIcon_);

    constructor.Bind("has_alt_ammo", &dmHasAltAmmo_);
    constructor.Bind("alt_text", &dmAltText_);
    constructor.Bind("has_alt_reserve", &dmHasAltReserve_);
    constructor.Bind("alt_reserve_text", &dmAltReserveText_);

    constructor.Bind("has_firemode", &dmHasFiremode_);
    constructor.Bind("firemode_pips", &dmFiremodePips_);
    constructor.Bind("firemode_label", &dmFiremodeLabel_);
    constructor.Bind("firemode_flash", &dmFiremodeFlash_);

    constructor.Bind("flashlight_on", &dmFlashlightOn_);

    constructor.Bind("slot0", &dmSlot0_);
    constructor.Bind("slot1", &dmSlot1_);
    constructor.Bind("slot2", &dmSlot2_);
    constructor.Bind("slot3", &dmSlot3_);

    constructor.Bind("anchor_left", &dmAnchorLeft_);
    constructor.Bind("anchor_top", &dmAnchorTop_);
    constructor.Bind("motion_transform", &dmMotionTransform_);

    modelHandle_ = constructor.GetModelHandle();
    return true;
}

void UiHost::LoadDocuments() {
    if (!context_) return;
    UnloadDocuments();

    vitalsDoc_ = context_->LoadDocument("ui/hud_vitals.rml");
    if (vitalsDoc_) {
        vitalsDoc_->Show();
        Log("Loaded ui/hud_vitals.rml.\n");
    } else {
        Log("Failed to load ui/hud_vitals.rml from %s.\n", GetAssetRootDir().c_str());
    }

    overlayDoc_ = context_->LoadDocument("ui/hud_overlay.rml");
    if (overlayDoc_) {
        overlayDoc_->Show();
        Log("Loaded ui/hud_overlay.rml.\n");
    } else {
        Log("Failed to load ui/hud_overlay.rml from %s.\n", GetAssetRootDir().c_str());
    }

    wpnselDoc_ = context_->LoadDocument("ui/hud_wpnsel.rml");
    if (wpnselDoc_) {
        wselRootEl_ = wpnselDoc_->GetElementById("wpn-selector-slot");
        wselGridEl_ = wpnselDoc_->GetElementById("wsel-grid");
        wselFootEl_ = wpnselDoc_->GetElementById("wsel-foot");
        if (Rml::Element* fp = wpnselDoc_->GetElementById("wsel-foot-pos")) {
            wselFootPosTxt_ = rmlui_dynamic_cast<Rml::ElementText*>(fp->AppendChild(wpnselDoc_->CreateTextNode("")));
        }
        wselFootHintEl_ = wpnselDoc_->GetElementById("wsel-foot-hint");
        if (wselFootHintEl_) {
            wselFootHintTxt_ = rmlui_dynamic_cast<Rml::ElementText*>(wselFootHintEl_->AppendChild(wpnselDoc_->CreateTextNode("")));
        }
        for (int s = 0; s < 10; ++s) {
            wselTabs_[s] = WselSlotTabDom{};
            wselTabs_[s].tab = wpnselDoc_->GetElementById("wsel-tab-" + std::to_string(s));
            wselTabs_[s].badge = wpnselDoc_->GetElementById("wsel-b-" + std::to_string(s));
            if (wselTabs_[s].badge) {
                wselTabs_[s].badgeTxt = rmlui_dynamic_cast<Rml::ElementText*>(
                    wselTabs_[s].badge->AppendChild(wpnselDoc_->CreateTextNode("")));
            }
        }
        wpnselDoc_->Hide();
        Log("Loaded ui/hud_wpnsel.rml (isolated zero-stutter weapon selector).\n");
    } else {
        Log("Failed to load ui/hud_wpnsel.rml from %s.\n", GetAssetRootDir().c_str());
    }

    menuDoc_ = context_->LoadDocument("ui/hud_menu.rml");
    if (menuDoc_) {
        ConfigMenu::Instance().AttachDocument(context_, menuDoc_);
        Log("Loaded ui/hud_menu.rml.\n");
    } else {
        Log("Failed to load ui/hud_menu.rml from %s.\n", GetAssetRootDir().c_str());
    }
}

void UiHost::UnloadDocuments() {
    ReleaseTextMenuMouse();
    ConfigMenu::Instance().DetachDocument();
    renderedArmorSegCount_ = 0;
    renderedArmorFills_.clear();
    renderedArmorTrails_.clear();
    lastArmorHitCls_ = false;
    lastArmorShatterCls_ = false;
    propCache_.clear();
    lastWselHighlightIdx_ = -1;
    lastWselFootPos_.clear();
    for (bool& v : mobNameVisible_) v = false;
    for (bool& v : tm3dVisible_) v = false;
    lastHevHazardsRml_.clear();
    lastEccoRml_.clear();
    lastPickupRml_.clear();
    lastIsacRml_.clear();
    lastRadarRangeRml_.clear();
    lastRadarInfoRml_.clear();
    lastAuxRml_.clear();
    lastWidgetsRml_.clear();
    lastWpnTelRml_.clear();
    lastFiremodeRml_.clear();
    lastSquadRml_.clear();
    lastSquadDomAt_ = -100.0;
    lastSquadCount_ = 0;
    lastCreditsRml_.clear();
    lastAmmoIconRml_.clear();
    lastAmmo2IconRml_.clear();
    lastAmmo2ResIconRml_.clear();
    lastCenterRml_.clear();
    lastTextMenuRml_.clear();
    lastVoteRml_.clear();
    lastDownedSpecRml_.clear();
    lastChatRml_.clear();
    lastChatCtxRml_.clear();
    chatVisLines_.clear();
    ClearChatSelection();
    CloseChatContextMenu();
    lastTargetSideRml_.clear();
    wselCards_.clear();
    wselSlotWeaponIds_.clear();
    wselRootEl_ = nullptr;
    wselGridEl_ = nullptr;
    wselFootEl_ = nullptr;
    wselFootPosTxt_ = nullptr;
    wselFootHintEl_ = nullptr;
    wselFootHintTxt_ = nullptr;
    for (int s = 0; s < 10; ++s) wselTabs_[s] = WselSlotTabDom{};
    lastWselGridVer_ = 0;
    lastWselSelVer_ = 0;
    lastWselCols_ = 0;
    lastWselLang_ = -1;
    lastWselSlot_ = -1;
    lastWselTotal_ = 0;
    lastWselFootHint_.clear();
    for (auto& s : lastTm3dRml_) s.clear();
    for (auto& s : lastMobNameRml_) s.clear();

    if (vitalsDoc_) {
        vitalsDoc_->Close();
        vitalsDoc_ = nullptr;
    }
    if (overlayDoc_) {
        overlayDoc_->Close();
        overlayDoc_ = nullptr;
    }
    if (wpnselDoc_) {
        wpnselDoc_->Close();
        wpnselDoc_ = nullptr;
    }
    if (menuDoc_) {
        menuDoc_->Close();
        menuDoc_ = nullptr;
    }
}

void UiHost::SetPropCached(Rml::Element* el, const char* key, const char* prop, const std::string& val) {
    if (!el) return;
    auto it = propCache_.find(key);
    if (it != propCache_.end() && it->second == val) return;
    el->SetProperty(prop, val);
    propCache_[key] = val;
}

void UiHost::RemovePropCached(Rml::Element* el, const char* key, const char* prop) {
    if (!el) return;
    auto it = propCache_.find(key);
    if (it != propCache_.end() && it->second == "\x02") return;
    el->RemoveProperty(prop);
    propCache_[key] = "\x02";
}

void UiHost::UpdateArmorBarDom(int armor, float trailingArmor, int baseArmor) {
    if (!vitalsDoc_) return;
    Rml::Element* row = vitalsDoc_->GetElementById("armor-row");
    if (!row) return;

    const auto& hs = GetHudState();
    const double now = hs.elapsedTime;
    const bool hitOn = (now - hs.lastArmorHitAt) >= 0.0 && (now - hs.lastArmorHitAt) < 0.22;
    const bool shatterOn = (now - hs.lastArmorBreakAt) >= 0.0 && (now - hs.lastArmorBreakAt) < 0.30;
    if (hitOn != lastArmorHitCls_) {
        row->SetClass("hit", hitOn);
        lastArmorHitCls_ = hitOn;
    }
    if (shatterOn != lastArmorShatterCls_) {
        row->SetClass("shatter", shatterOn);
        lastArmorShatterCls_ = shatterOn;
    }

    const float step = static_cast<float>(baseArmor) / 10.0f;
    const float maxShownArmor = (std::max)(static_cast<float>(armor), trailingArmor);
    const float maxOverArmor = (std::max)(0.0f, maxShownArmor - static_cast<float>(baseArmor));
    const float curOverArmor = (std::max)(0.0f, static_cast<float>(armor) - static_cast<float>(baseArmor));

    // Authentic Division 2 live-elastic bonus armor barcode:
    // - Bonus cell count scales dynamically with current/trailing over-armor (never leaves stale empty boxes)
    // - Capped at 36 blue + 10 white = 46 bars with crisp 1.5dp gaps so adjacent bars never fuse on subpixels
    // - Each blue cell spans (maxOverArmor / bonusSegCount), so steady-state bonus armor (even AP=125) is
    //   100% solid blue with zero half-empty dark cell, while taking damage reveals the icy-blue trail on the right
    //   and smoothly collapses the barcode inward as trailingArmor catches up!
    constexpr int kMaxBonusSegs = 36;
    int bonusSegCount = 0;
    float bonusStep = step;
    if (maxOverArmor > 0.01f) {
        float exactBars = 0.0f;
        const float tier1 = 15.0f * step; // +150 AP (10 AP / bar -> 1..15 bars)
        const float tier2 = 55.0f * step; // +550 AP (30 AP / bar -> 15..28 bars)
        if (maxOverArmor <= tier1) {
            exactBars = maxOverArmor / step;
        } else if (maxOverArmor <= tier2) {
            exactBars = 15.0f + (maxOverArmor - tier1) / (3.0f * step);
        } else {
            exactBars = 28.0f + (maxOverArmor - tier2) / (10.0f * step);
        }
        bonusSegCount = std::clamp(static_cast<int>(std::lround(exactBars)), 1, kMaxBonusSegs);
        bonusStep = maxOverArmor / static_cast<float>(bonusSegCount);
    }
    const int totalSegCount = 10 + bonusSegCount;

    if (renderedArmorSegCount_ != totalSegCount) {
        row->SetClass("dense", totalSegCount > 10 && totalSegCount <= 20);
        row->SetClass("ultradense", totalSegCount > 20 && totalSegCount <= 30);
        row->SetClass("barcode", totalSegCount > 30);
        std::string rml;
        rml.reserve(static_cast<size_t>(totalSegCount) * 112);
        for (int i = 0; i < totalSegCount; ++i) {
            const bool isBonus = (i >= 10);
            rml += isBonus
                       ? "<div class=\"armor-cell bonus\"><div class=\"armor-cell-trail\"></div><div class=\"armor-cell-fill bonus\"></div></div>"
                       : "<div class=\"armor-cell\"><div class=\"armor-cell-trail\"></div><div class=\"armor-cell-fill\"></div></div>";
        }
        row->SetInnerRML(rml);
        renderedArmorSegCount_ = totalSegCount;
        renderedArmorFills_.assign(static_cast<size_t>(totalSegCount), -1);
        renderedArmorTrails_.assign(static_cast<size_t>(totalSegCount), -1);
    }

    const int childCount = row->GetNumChildren();
    const int count = (std::min)(childCount, totalSegCount);
    if (static_cast<int>(renderedArmorFills_.size()) < count) {
        renderedArmorFills_.resize(static_cast<size_t>(count), -1);
        renderedArmorTrails_.resize(static_cast<size_t>(count), -1);
    }
    for (int i = 0; i < count; ++i) {
        const bool isBonus = (i >= 10);
        float fillPct = 0.0f;
        float trailPct = 0.0f;
        if (!isBonus) {
            const float segStart = static_cast<float>(i) * step;
            fillPct = std::clamp((static_cast<float>(armor) - segStart) / step, 0.0f, 1.0f) * 100.0f;
            trailPct = std::clamp((maxShownArmor - segStart) / step, 0.0f, 1.0f) * 100.0f;
        } else {
            const float segStart = static_cast<float>(i - 10) * bonusStep;
            fillPct = std::clamp((curOverArmor - segStart) / bonusStep, 0.0f, 1.0f) * 100.0f;
            trailPct = std::clamp((maxOverArmor - segStart) / bonusStep, 0.0f, 1.0f) * 100.0f;
        }
        int fillQ = static_cast<int>(std::lround(fillPct * 10.0f));
        int trailQ = static_cast<int>(std::lround(trailPct * 10.0f));

        bool dirtyFill = (renderedArmorFills_[static_cast<size_t>(i)] != fillQ);
        bool dirtyTrail = (renderedArmorTrails_[static_cast<size_t>(i)] != trailQ);
        if (!dirtyFill && !dirtyTrail) continue;

        Rml::Element* cell = row->GetChild(i);
        if (!cell || cell->GetNumChildren() < 2) continue;

        if (dirtyTrail) {
            renderedArmorTrails_[static_cast<size_t>(i)] = trailQ;
            if (Rml::Element* trail = cell->GetChild(0)) {
                char tbuf[24];
                std::snprintf(tbuf, sizeof(tbuf), "%.1f%%", static_cast<float>(trailQ) * 0.1f);
                trail->SetProperty("width", tbuf);
            }
        }
        if (dirtyFill) {
            renderedArmorFills_[static_cast<size_t>(i)] = fillQ;
            if (Rml::Element* fill = cell->GetChild(1)) {
                char wbuf[24];
                std::snprintf(wbuf, sizeof(wbuf), "%.1f%%", static_cast<float>(fillQ) * 0.1f);
                fill->SetProperty("width", wbuf);
            }
        }
    }
}

void UiHost::UpdateHevHazardsDom() {
    if (!vitalsDoc_) return;
    Rml::Element* container = vitalsDoc_->GetElementById("hev-hazards");
    if (!container) return;

    std::string rml;
    if (IsHevStatusEnabled()) {
        struct HazardMeta {
            const char* cssClass;
            const char* iconPath;
            const char* label;
        };
        static constexpr HazardMeta kMeta[HudState::kNumHevHazards] = {
            {"haz-burn",   "../icons/haz_burn.tga",   "FIRE"},
            {"haz-freeze", "../icons/haz_freeze.tga", "CRYO"},
            {"haz-shock",  "../icons/haz_shock.tga",  "SHOCK"},
            {"haz-drown",  "../icons/haz_drown.tga",  "O2"},
            {"haz-gas",    "../icons/haz_gas.tga",    "GAS"},
            {"haz-poison", "../icons/haz_poison.tga", "BIO"},
            {"haz-rad",    "../icons/haz_rad.tga",    "RAD"},
            {"haz-acid",   "../icons/haz_acid.tga",   "ACID"},
        };

        const auto& s = GetHudState();
        const double now = s.elapsedTime;
        for (size_t i = 0; i < HudState::kNumHevHazards; ++i) {
            double rem = s.hevHazardExpireAt[i] - now;
            if (rem <= 0.0) continue;

            float fade = (rem < 0.45) ? std::clamp(static_cast<float>(rem / 0.45), 0.0f, 1.0f) : 1.0f;
            float pulse = 0.64f + 0.36f * (0.5f + 0.5f * static_cast<float>(std::sin(now * 9.0 + static_cast<double>(i))));
            float alpha = fade * pulse;

            char opBuf[32];
            std::snprintf(opBuf, sizeof(opBuf), "opacity: %.2f;", alpha);
            rml += "<div class=\"hev-chip ";
            rml += kMeta[i].cssClass;
            rml += "\" style=\"";
            rml += opBuf;
            rml += "\"><img class=\"hev-ico\" src=\"";
            rml += kMeta[i].iconPath;
            rml += "\" /><span class=\"hev-lbl\">";
            rml += kMeta[i].label;
            rml += "</span></div>";
        }
    }

    if (rml != lastHevHazardsRml_) {
        container->SetInnerRML(rml);
        lastHevHazardsRml_ = std::move(rml);
    }
}

void UiHost::UpdateEccoBadgesDom() {
    if (!vitalsDoc_) return;
    Rml::Element* container = vitalsDoc_->GetElementById("ecco-badges");
    if (!container) return;

    std::string rml;
    if (IsBridgeEnabled()) {
        const auto& badges = ServerBridge::Instance().GetBuffBadges();
        if (!badges.empty()) {
            const size_t maxShown = 6;
            const size_t limit = (std::min)(badges.size(), maxShown);
            for (size_t i = 0; i < limit; ++i) {
                const auto& b = badges[i];
                rml += b.isRune ? "<div class=\"buff-badge buff-rune\">" : "<div class=\"buff-badge buff-rtd\">";
                rml += "<span class=\"buff-k\">" + EscapeRml(b.label) + "</span>";
                if (!b.timeTag.empty() && b.timeTag != "--") {
                    rml += "<span class=\"buff-v\">" + EscapeRml(b.timeTag) + "</span>";
                }
                rml += "</div>";
            }
            if (badges.size() > maxShown) {
                rml += "<div class=\"buff-badge buff-rune\"><span class=\"buff-k\">+" +
                       std::to_string(badges.size() - maxShown) + "</span></div>";
            }
        }
    }

    if (rml != lastEccoRml_) {
        container->SetInnerRML(rml);
        lastEccoRml_ = std::move(rml);
    }
}

void UiHost::UpdateVitalsCreditsDom(bool hiddenByTacSlot) {
    if (!vitalsDoc_) return;
    Rml::Element* container = vitalsDoc_->GetElementById("vitals-credits");
    if (!container) return;

    std::string rml;
    const auto& hud = GetHudState();
    if (!hiddenByTacSlot && IsEccoCreditsEnabled() && hud.credits.active) {
        double dAge = hud.elapsedTime - hud.credits.deltaAt;
        if (hud.credits.lastDelta != 0 && dAge >= 0.0 && dAge < 2.2) {
            float dAlpha = (dAge > 1.5) ? std::clamp(static_cast<float>((2.2 - dAge) / 0.7), 0.0f, 1.0f) : 1.0f;
            float dLift = -std::clamp(static_cast<float>(dAge) * 4.0f, 0.0f, 6.0f);
            char dSty[64];
            std::snprintf(dSty, sizeof(dSty), "opacity: %.2f; transform: translateY(%.1fdp);", dAlpha, dLift);
            bool pos = hud.credits.lastDelta > 0;
            rml += pos ? "<div class=\"vcr-delta pos\" style=\"" : "<div class=\"vcr-delta neg\" style=\"";
            rml += dSty;
            rml += "\">";
            rml += pos ? "+" : "-";
            rml += "$";
            rml += std::to_string(pos ? hud.credits.lastDelta : -hud.credits.lastDelta);
            rml += "</div>";
        }

        rml += "<div class=\"vcr-pill\"><span class=\"vcr-cur\">$</span>";
        rml += "<span class=\"vcr-val\">" + std::to_string(hud.credits.balance) + "</span></div>";
    }

    if (rml != lastCreditsRml_) {
        container->SetInnerRML(rml);
        lastCreditsRml_ = std::move(rml);
    }
}

void UiHost::UpdateAmmoIconsDom() {
    if (!vitalsDoc_) return;
    const auto& s = GetHudState();

    // Resolve full weapon sprite txt key (includes custom CustWeapon / WeaponSpr subdirectories!)
    std::string sprKey;
    if (s.hasActiveWeapon && s.weaponId > 0) {
        std::string dummyLbl;
        WeaponSelector::Instance().GetWeaponDisplayAndSprite(s.weaponId, dummyLbl, sprKey);
    }
    if (sprKey.empty()) sprKey = s.rawWeaponSpriteName;

    const bool readyGl = (renderInterface_ && renderInterface_->IsReady());
    const bool hasPrimaryAmmo = s.hasActiveWeapon && (s.clip >= 0 || s.ammoType >= 0);
    const bool hasAlt = (s.clip2 >= 0 || s.ammo2Type >= 0);
    const bool hasAltRes = (s.clip2 >= 0 && s.ammo2Type >= 0);

    std::string rmlPrimary;
    if (readyGl && hasPrimaryAmmo && !sprKey.empty()) {
        if (const CachedWeaponIcon* ico = WeaponIconCache::Instance().GetOrLoad(
                renderInterface_->GetGl(), sprKey, SpriteIconKind::Ammo)) {
            if (ico->texId && ico->width > 0 && ico->height > 0) {
                const float aspect = static_cast<float>(ico->width) / static_cast<float>(ico->height);
                float hDp = 14.5f;
                float wDp = hDp * aspect;
                if (wDp > 20.0f) {
                    wDp = 20.0f;
                    hDp = wDp / (std::max)(0.25f, aspect);
                }
                if (hDp < 9.0f) hDp = 9.0f;
                char sbuf[56];
                std::snprintf(sbuf, sizeof(sbuf), "width: %.1fdp; height: %.1fdp;", wDp, hDp);
                rmlPrimary = "<img class=\"ammo-ico\" src=\"$ammo_icon:" + EscapeRml(sprKey) +
                             "\" style=\"" + std::string(sbuf) + "\" />";
            }
        }
    }

    const bool nextHasAmmoIcon = !rmlPrimary.empty();
    if (dmHasAmmoIcon_ != nextHasAmmoIcon) {
        dmHasAmmoIcon_ = nextHasAmmoIcon;
        if (modelHandle_) modelHandle_.DirtyVariable("has_ammo_icon");
    }

    if (Rml::Element* el = vitalsDoc_->GetElementById("ammo-icon-slot")) {
        if (rmlPrimary != lastAmmoIconRml_) {
            el->SetInnerRML(rmlPrimary);
            lastAmmoIconRml_ = std::move(rmlPrimary);
        }
    }

    std::string rmlAlt;
    std::string rmlAltRes;
    if (hasAlt) {
        std::string altImg;
        if (readyGl && !sprKey.empty()) {
            if (const CachedWeaponIcon* altIcon = WeaponIconCache::Instance().GetOrLoad(
                    renderInterface_->GetGl(), sprKey, SpriteIconKind::Ammo2)) {
                if (altIcon->texId && altIcon->width > 0 && altIcon->height > 0) {
                    const float aspect = static_cast<float>(altIcon->width) / static_cast<float>(altIcon->height);
                    float hDp = hasAltRes ? 11.5f : 13.5f;
                    float wDp = hDp * aspect;
                    const float maxW = hasAltRes ? 15.0f : 19.0f;
                    if (wDp > maxW) {
                        wDp = maxW;
                        hDp = wDp / (std::max)(0.25f, aspect);
                    }
                    if (hDp < 8.0f) hDp = 8.0f;
                    char sbuf[56];
                    std::snprintf(sbuf, sizeof(sbuf), "width: %.1fdp; height: %.1fdp;", wDp, hDp);
                    altImg = "<img class=\"ammo2-ico\" src=\"$ammo2_icon:" + EscapeRml(sprKey) +
                             "\" style=\"" + std::string(sbuf) + "\" />";
                }
            }
        }
        if (hasAltRes) {
            rmlAltRes = std::move(altImg);
        } else {
            rmlAlt = !altImg.empty() ? std::move(altImg) : std::string("<span class=\"alt-tag\">ALT</span>");
        }
    }

    if (Rml::Element* el2 = vitalsDoc_->GetElementById("ammo2-icon-slot")) {
        if (rmlAlt != lastAmmo2IconRml_) {
            el2->SetInnerRML(rmlAlt);
            lastAmmo2IconRml_ = std::move(rmlAlt);
        }
    }
    if (Rml::Element* el2r = vitalsDoc_->GetElementById("ammo2-res-icon-slot")) {
        if (rmlAltRes != lastAmmo2ResIconRml_) {
            el2r->SetInnerRML(rmlAltRes);
            lastAmmo2ResIconRml_ = std::move(rmlAltRes);
        }
    }
}

namespace {

std::string FormatAuxKicker(const std::string& slotId) {
    if (slotId == "GhostObserver") return "SHD // OBSERVER LINK";
    if (slotId == "Breakables") return "ISAC // STRUCTURAL SCAN";
    if (slotId == "PetNameplate") return "SHD // COMPANION UNIT";
    if (slotId == "InvList") return "ISAC // ASSET INVENTORY";
    if (slotId == "PlayerStatusHud") return "SHD // AGENT STATUS";
    if (slotId == "__HudPreview") return "HUD // PREVIEW";
    return "SHD // " + slotId;
}

bool IsHeadshotTag(const std::string& tag) {
    return tag.find("Head") != std::string::npos ||
           tag.find("HEAD") != std::string::npos ||
           tag.find("\xE7\x88\x86\xE5\xA4\xB4") != std::string::npos; // "爆头"
}

std::vector<std::string> ExtractAffixChips(const std::string& affix) {
    std::vector<std::string> chips;
    size_t pos = 0;
    while (pos < affix.size()) {
        size_t lb = affix.find('[', pos);
        if (lb == std::string::npos) break;
        size_t rb = affix.find(']', lb + 1);
        if (rb == std::string::npos) break;
        if (rb > lb + 1) {
            chips.push_back(affix.substr(lb + 1, rb - lb - 1));
        }
        pos = rb + 1;
    }
    if (chips.empty() && !affix.empty()) {
        chips.push_back(affix);
    }
    return chips;
}

} // namespace

void UiHost::UpdateOverlayDom() {
    if (!overlayDoc_) return;

    const auto& br = ServerBridge::Instance();
    const float ovScale = GetEffectiveOverlayScale();
    const float minimapScale = GetMinimapScale();
    const float menuScale = GetTextMenuScale();
    const std::string ovScaleStr = FormatScaleProp(ovScale);
    const std::string minimapScaleStr = FormatScaleProp(minimapScale);
    const std::string menuScaleStr = FormatScaleProp(menuScale);
    const std::string wpnScaleStr = FormatScaleProp(GetWpnScale());
    const std::string centerScaleStr = FormatScaleProp(GetCenterScale());
    const std::string isacScaleStr = FormatScaleProp(GetIsacScale());
    const std::string voteScaleStr = FormatScaleProp(GetVoteScale());

    // Plan A: Shop-style side-by-side cascade avoidance when CTextMenu is open
    const auto& hs = GetHudState();
    const float menuGoal = (IsTextMenuEnabled() && SystemUiRouter::Instance().GetTextMenu().displayed) ? 1.0f : 0.0f;
    menuDodgeBlend_ += (menuGoal - menuDodgeBlend_) * std::clamp(hs.deltaTime * 12.0f, 0.0f, 1.0f);
    if (std::fabs(menuDodgeBlend_ - menuGoal) < 0.003f) menuDodgeBlend_ = menuGoal;
    const float menuEase = menuDodgeBlend_ * menuDodgeBlend_ * (3.0f - 2.0f * menuDodgeBlend_);
    const float uiW = context_ ? static_cast<float>((std::max)(640, context_->GetDimensions().x))
                               : static_cast<float>((std::max)(640, hs.screenWidth));
    const float dpR = context_ ? context_->GetDensityIndependentPixelRatio() : 1.0f;
    const float menuRightPct = std::clamp(
        GetTextMenuXPercent() + (374.0f * menuScale * dpR * 100.0f / uiW), 10.0f, 65.0f);

    // 1. Top-Center Banner: Emergency (Roulette/AdminSay) > ISAC Transmission
    //    Division 2 two-stage boot-up (scaleX lock-in + 2-frame flicker + SHD orange/gold sweep beam!)
    if (Rml::Element* isacEl = overlayDoc_->GetElementById("isac-banner-slot")) {
        char ixBuf[24], iyBuf[24];
        std::snprintf(ixBuf, sizeof(ixBuf), "%.2f%%", GetIsacXPercent());
        std::snprintf(iyBuf, sizeof(iyBuf), "%.2f%%", GetIsacYPercent());
        SetPropCached(isacEl, "isac.l", "left", ixBuf);
        SetPropCached(isacEl, "isac.t", "top", iyBuf);
        SetPropCached(isacEl, "isac.s", "transform", isacScaleStr);
        std::string rml;
        const BridgePanelItem* emerg = IsBridgeEnabled() ? br.GetEmergencyPanel() : nullptr;

        auto makeBannerIntro = [&](float baseAlpha, double ageSec, const char* sweepCls) -> std::pair<std::string, std::string> {
            float age = static_cast<float>((std::max)(0.0, ageSec));
            // 150ms crisp ease-out scaleX + subtle 2-frame hardware boot lock-in flicker
            float inT = std::clamp(age / 0.15f, 0.0f, 1.0f);
            float inv = 1.0f - inT;
            float ease = 1.0f - inv * inv * inv;
            float scaleX = 0.78f + 0.22f * ease;
            float dy = -(1.0f - baseAlpha) * 12.0f - (1.0f - ease) * 6.0f;
            float bootFlicker = 1.0f;
            if (age > 0.035f && age < 0.068f) bootFlicker = 0.58f;
            char styBuf[112];
            std::snprintf(styBuf, sizeof(styBuf),
                          "opacity: %.2f; transform: translateY(%.1fdp) scaleX(%.3f);",
                          baseAlpha * bootFlicker, dy, scaleX);

            std::string sweepHtml;
            if (age >= 0.05f && age <= 0.45f) {
                float st = (age - 0.05f) / 0.40f;
                float sinv = 1.0f - st;
                float sx = -105.0f + (1.0f - sinv * sinv) * 705.0f;
                float sop = std::sin(st * 3.14159f) * 0.88f;
                char sBuf[96];
                std::snprintf(sBuf, sizeof(sBuf),
                              "opacity: %.2f; transform: translateX(%.1fdp);", sop, sx);
                sweepHtml = "<div class=\"shd-sweep-beam";
                if (sweepCls && sweepCls[0]) {
                    sweepHtml += " ";
                    sweepHtml += sweepCls;
                }
                sweepHtml += "\" style=\"";
                sweepHtml += sBuf;
                sweepHtml += "\"></div>";
            }
            return {std::string(styBuf), std::move(sweepHtml)};
        };

        if (emerg && !emerg->lines.empty()) {
            auto [wrapSty, sweepHtml] = makeBannerIntro(emerg->alpha, hs.elapsedTime - emerg->bornAt, "red");
            std::string kicker = (emerg->slotId == "Roulette") ? "SHD // MAP ROULETTE" : "ISAC // PRIORITY BROADCAST";
            rml += "<div class=\"isac-wrap\" style=\"" + wrapSty + "\"><div class=\"isac-main glass-tile emergency\">";
            rml += "<img class=\"frosted-bg\" src=\"$backdrop_blur\" />" + sweepHtml;
            rml += "<div class=\"isac-main-inner\">";
            rml += "<div class=\"isac-kicker\"><div class=\"isac-diamond\"></div><span>" + kicker + "</span></div>";
            rml += "<div class=\"isac-title\">" + EscapeRml(emerg->lines[0]) + "</div>";
            rml += "</div><div class=\"isac-accent-bar\"></div></div>";
            if (emerg->lines.size() > 1) {
                std::string sub;
                for (size_t i = 1; i < emerg->lines.size(); ++i) {
                    if (i > 1) sub += "  |  ";
                    sub += emerg->lines[i];
                }
                rml += "<div class=\"isac-sub glass-tile\"><img class=\"frosted-bg\" src=\"$backdrop_blur\" />";
                rml += "<div class=\"isac-sub-inner\">" + EscapeRml(sub) + "</div></div>";
            }
            rml += "</div>";
        } else if (IsIsacEnabled()) {
            const auto& banner = IsacRouter::Instance().GetPrimaryBanner();
            if (banner.active && !banner.visibleTitle.empty()) {
                auto [wrapSty, sweepHtml] = makeBannerIntro(banner.alpha, hs.elapsedTime - banner.startTime, "");
                const bool stillTyping = (banner.visibleTitle.size() < banner.title.size());
                rml += "<div class=\"isac-wrap\" style=\"" + wrapSty + "\"><div class=\"isac-main glass-tile\">";
                rml += "<img class=\"frosted-bg\" src=\"$backdrop_blur\" />" + sweepHtml;
                rml += "<div class=\"isac-main-inner\">";
                rml += "<div class=\"isac-kicker\"><div class=\"isac-diamond\"></div><span>ISAC // TRANSMISSION</span></div>";
                rml += "<div class=\"isac-title\">" + EscapeRml(banner.visibleTitle);
                if (stillTyping) {
                    rml += "<span class=\"isac-cursor\"></span>";
                }
                rml += "</div></div><div class=\"isac-accent-bar\"></div></div>";

                if (!banner.visibleSubtitle.empty()) {
                    rml += "<div class=\"isac-sub glass-tile\">";
                    rml += "<img class=\"frosted-bg\" src=\"$backdrop_blur\" />";
                    rml += "<div class=\"isac-sub-inner\">" + EscapeRml(banner.visibleSubtitle) + "</div>";
                    rml += "</div>";
                }
                rml += "</div>";
            }
        }
        if (rml != lastIsacRml_) {
            isacEl->SetInnerRML(rml);
            lastIsacRml_ = std::move(rml);
        }
    }

    // 2. Top-Left Division 2 Minimap Range Tag & Unified Adjacent Info Rail (Ref 2)
    //    Displays: Map Name + In Conflict -> Crosshair Target (ch4) -> ISAC Objectives -> HUD_PRINTNOTIFY
    const float mmX = GetMinimapXPercent();
    const float mmY = GetMinimapYPercent();
    if (Rml::Element* rngEl = overlayDoc_->GetElementById("radar-range-slot")) {
        // Place range tag cleanly at bottom-left edge of circular radar bezel (avoids RTSS/top-left collision)
        const float uiH = context_ ? static_cast<float>((std::max)(480, context_->GetDimensions().y))
                                   : static_cast<float>((std::max)(480, hs.screenHeight));
        const float rangeTopOffPct = (130.0f * minimapScale * dpR * 100.0f / uiH);
        char rxBuf[24], ryBuf[24];
        std::snprintf(rxBuf, sizeof(rxBuf), "%.2f%%", mmX);
        std::snprintf(ryBuf, sizeof(ryBuf), "%.2f%%", std::clamp(mmY + rangeTopOffPct, 0.5f, 92.0f));
        SetPropCached(rngEl, "rng.l", "left", rxBuf);
        SetPropCached(rngEl, "rng.t", "top", ryBuf);
        SetPropCached(rngEl, "rng.s", "transform", minimapScaleStr);

        std::string rml = IsMinimapEnabled()
                              ? ("<span class=\"radar-range-tag\">" + std::to_string(GetMinimapRangeMeters()) + "m</span>")
                              : "";
        if (rml != lastRadarRangeRml_) {
            rngEl->SetInnerRML(rml);
            lastRadarRangeRml_ = std::move(rml);
        }
    }

    if (Rml::Element* railEl = overlayDoc_->GetElementById("radar-info-slot")) {
        float railOffsetPct = IsMinimapEnabled() ? (164.0f * minimapScale * dpR * 100.0f / uiW) : 0.0f;
        float railX = IsRailAutoX() ? std::clamp(mmX + railOffsetPct, 0.5f, 80.0f) : GetRailXPercent();
        float railY = IsRailAutoX() ? mmY : GetRailYPercent();
        char ixBuf[24], iyBuf[24];
        std::snprintf(ixBuf, sizeof(ixBuf), "%.2f%%", railX);
        std::snprintf(iyBuf, sizeof(iyBuf), "%.2f%%", railY);
        SetPropCached(railEl, "rail.l", "left", ixBuf);
        SetPropCached(railEl, "rail.t", "top", iyBuf);
        SetPropCached(railEl, "rail.s", "transform", FormatScaleProp(GetRailScale()));

        std::string rml = "<div class=\"tl-rail\">";

        // Row 1: Current Map Name (clean Division 2 top-left header, no "In Conflict" red pill)
        const char* rawLevel = g_engfuncs.pfnGetLevelName ? g_engfuncs.pfnGetLevelName() : "";
        std::string mapName = FormatCleanMapName(rawLevel);
        rml += "<div class=\"tl-map-row\"><div class=\"tl-map-diamond\"></div>";
        rml += "<span class=\"tl-map-name\">" + EscapeRml(mapName) + "</span>";
        rml += "</div>";

        // Shared Division 2 live-elastic barcode armor row builder for Target Info Cards
        auto appendBarcodeArmorHtml = [](std::string& dst, int armor, int maxArmor, bool isPlayerTarget,
                                         const char* rowCls, const char* segCls, const char* fillCls,
                                         int baseSegs, int maxBonusSegs) {
            const int baseAp = (std::max)(1, GetBaseMaxArmor());
            const float curAp = static_cast<float>((std::max)(0, armor));
            if (isPlayerTarget || armor > baseAp) {
                const float apStep = static_cast<float>(baseAp) / static_cast<float>(baseSegs);
                const float overAp = (std::max)(0.0f, curAp - static_cast<float>(baseAp));
                int bonusSegs = 0;
                float bonusStep = apStep;
                if (overAp > 0.01f) {
                    const float tier1 = static_cast<float>(baseSegs + 3) * apStep;
                    const float tier2 = static_cast<float>(baseSegs * 5) * apStep;
                    float exact = 0.0f;
                    if (overAp <= tier1) {
                        exact = overAp / apStep;
                    } else if (overAp <= tier2) {
                        exact = static_cast<float>(baseSegs + 3) + (overAp - tier1) / (3.0f * apStep);
                    } else {
                        exact = static_cast<float>(baseSegs + 3) + (tier2 - tier1) / (3.0f * apStep) + (overAp - tier2) / (10.0f * apStep);
                    }
                    bonusSegs = std::clamp(static_cast<int>(std::lround(exact)), 1, maxBonusSegs);
                    bonusStep = overAp / static_cast<float>(bonusSegs);
                }
                const int totalSegs = baseSegs + bonusSegs;
                dst += "<div class=\"";
                dst += rowCls;
                if (totalSegs > baseSegs + 8) dst += " barcode";
                else if (totalSegs > baseSegs + 2) dst += " dense";
                dst += "\">";
                for (int s = 0; s < totalSegs; ++s) {
                    const bool isBonus = (s >= baseSegs);
                    float f = isBonus
                                  ? std::clamp((overAp - static_cast<float>(s - baseSegs) * bonusStep) / bonusStep, 0.0f, 1.0f) * 100.0f
                                  : std::clamp((curAp - static_cast<float>(s) * apStep) / apStep, 0.0f, 1.0f) * 100.0f;
                    char ab[16];
                    std::snprintf(ab, sizeof(ab), "%.0f%%", f);
                    dst += "<div class=\"";
                    dst += segCls;
                    dst += "\"><div class=\"";
                    dst += fillCls;
                    if (isBonus) dst += " over";
                    dst += "\" style=\"width: ";
                    dst += ab;
                    dst += ";\"></div></div>";
                }
                dst += "</div>";
            } else {
                float apNorm = std::clamp(curAp / static_cast<float>((std::max)(1, maxArmor)), 0.0f, 1.0f);
                dst += "<div class=\"";
                dst += rowCls;
                dst += "\">";
                for (int s = 0; s < baseSegs; ++s) {
                    float f = std::clamp(apNorm * static_cast<float>(baseSegs) - static_cast<float>(s), 0.0f, 1.0f) * 100.0f;
                    char ab[16];
                    std::snprintf(ab, sizeof(ab), "%.0f%%", f);
                    dst += "<div class=\"";
                    dst += segCls;
                    dst += "\"><div class=\"";
                    dst += fillCls;
                    dst += "\" style=\"width: ";
                    dst += ab;
                    dst += ";\"></div></div>";
                }
                dst += "</div>";
            }
        };

        // Helper to build unified Division 2 Target Info strip (Players / NPC / Breakables)
        auto buildTargetInfoHtml = [&](const TargetInfoState& ti, bool fromRight) -> std::string {
            std::string cls = "tl-target-wrap";
            if (ti.kind == TargetKind::Enemy) cls += " hostile";
            else if (ti.kind == TargetKind::Player || ti.kind == TargetKind::Ally) cls += " ally";
            else if (ti.kind == TargetKind::Breakable) cls += " breakable";

            char styBuf[80];
            float slideDir = fromRight ? (ti.slideY * 1.4f) : (-ti.slideY * 1.4f);
            std::snprintf(styBuf, sizeof(styBuf), "opacity: %.2f; transform: translateX(%.1fdp);",
                          ti.alpha, slideDir);
            std::string out = "<div class=\"" + cls + "\" style=\"";
            out += styBuf;
            out += "\"><div class=\"tl-target-strip\">";
            out += "<div class=\"tgt-icon-box\"><div class=\"tgt-icon-diamond\"></div></div>";

            std::string shortName = ti.displayName;
            if (shortName.size() > 22) shortName.resize(22);
            out += "<div class=\"tgt-name-col\"><span class=\"tgt-name\">" + EscapeRml(shortName) + "</span>";
            if (!ti.extraMeta.empty()) {
                out += "<span class=\"tgt-sub-tag\">" + EscapeRml(ti.extraMeta) + "</span>";
            }
            out += "</div>";

            if (ti.hasHealth) {
                const bool isPlayerTgt = (ti.kind == TargetKind::Player);
                const bool showArmor = (ti.hasArmor && ti.armor > 0);
                const int baseHp = (std::max)(1, GetBaseMaxHealth());
                out += "<div class=\"tgt-bars-col\">";
                if (showArmor) {
                    appendBarcodeArmorHtml(out, ti.armor, ti.maxArmor, isPlayerTgt,
                                           "tgt-ap-row", "tgt-ap-seg", "tgt-ap-fill", 5, 10);
                }
                if (isPlayerTgt && !ti.isInvincible && ti.health > baseHp) {
                    float denom = static_cast<float>(ti.health);
                    float basePct = std::clamp(static_cast<float>(baseHp) * 100.0f / denom, 0.0f, 100.0f);
                    float overPct = std::clamp(100.0f - basePct, 0.0f, 100.0f);
                    char bb[20], ob[20];
                    std::snprintf(bb, sizeof(bb), "%.1f%%", basePct);
                    std::snprintf(ob, sizeof(ob), "%.1f%%", overPct);
                    out += "<div class=\"tgt-hp-track\"><div class=\"tgt-hp-fill\" style=\"width: ";
                    out += bb;
                    out += ";\"></div><div class=\"tgt-hp-over\" style=\"left: ";
                    out += bb;
                    out += "; width: ";
                    out += ob;
                    out += ";\"></div></div></div>";
                } else {
                    float denom = isPlayerTgt ? static_cast<float>(baseHp) : static_cast<float>((std::max)(1, ti.maxHealth));
                    float hpPct = ti.isInvincible
                                      ? 100.0f
                                      : std::clamp(static_cast<float>(ti.health) * 100.0f / denom, 0.0f, 100.0f);
                    char hbuf[20];
                    std::snprintf(hbuf, sizeof(hbuf), "%.1f%%", hpPct);
                    out += "<div class=\"tgt-hp-track\"><div class=\"tgt-hp-fill";
                    if (ti.isInvincible) out += " inv";
                    out += "\" style=\"width: ";
                    out += hbuf;
                    out += ";\"></div></div></div>";
                }

                out += "<div class=\"tgt-nums\">";
                if (ti.isInvincible) {
                    out += "<span class=\"tgt-num-hp inv\">INV</span>";
                } else if (ti.killed) {
                    out += "<span class=\"tgt-num-hp dead\">" +
                           ((ti.kind == TargetKind::Breakable)
                                ? TrStr("tgt.broken", "\xE5\xB7\xB2\xE7\xA0\xB4\xE5\x9D\x8F")
                                : TrStr("tgt.killed", "\xE5\xB7\xB2\xE5\x87\xBB\xE6\x9D\x80")) +
                           "</span>";
                } else {
                    out += "<span class=\"tgt-num-hp\">" + std::to_string(ti.health) + "</span>";
                }
                if (showArmor) {
                    out += "<span class=\"tgt-num-ap\">+" + std::to_string(ti.armor) + "</span>";
                }
                out += "</div>";
            }
            out += "</div>";

            // Breakable / Structural trait tags from Nullplay BreakablesHudInfo ([撬钳即碎], [免疫], [显示HUD], etc.)
            if (!ti.tags.empty()) {
                out += "<div class=\"tgt-tags-row\">";
                for (const auto& tg : ti.tags) {
                    out += "<span class=\"tgt-trait-chip\">[" + EscapeRml(tg) + "]</span>";
                }
                out += "</div>";
            }
            out += "</div>";
            return out;
        };

        // Row 2 (optional): Crosshair Target Bar inside Top-Left Minimap Rail when sdiv_target_pos == 3
        if (GetTargetInfoMode() == 1 && GetTargetInfoPos() == 3) {
            const auto& ti = SystemUiRouter::Instance().GetTargetInfo();
            if (ti.active && ti.alpha > 0.01f && !ti.displayName.empty()) {
                rml += buildTargetInfoHtml(ti, false);
            }
        }

        // Main-HUD-Docked Target Info Card (sdiv_target_pos: 0=Above [default], 1=Left, 2=Right):
        // Supports Style 0 (战术档案) & Style 1 (镜像副翼) + exact lockstep HUD movement/jump/hit physics!
        if (Rml::Element* tSideEl = overlayDoc_->GetElementById("target-side-slot")) {
            std::string sideRml;
            const int tPos = GetTargetInfoPos();
            if (GetTargetInfoMode() == 1 && tPos >= 0 && tPos <= 2) {
                const auto& ti = SystemUiRouter::Instance().GetTargetInfo();
                if (ti.active && ti.alpha > 0.01f && !ti.displayName.empty()) {
                    const float baseX = anchorInitialized_
                                            ? curAnchorX_
                                            : (hs.isThirdPerson ? GetHud3pXPercent() : GetHud1pXPercent());
                    const float baseY = anchorInitialized_
                                            ? curAnchorY_
                                            : (hs.isThirdPerson ? GetHud3pYPercent() : GetHud1pYPercent());
                    const int tStyle = GetTargetInfoStyle();
                    const float hudWPercent = (352.0f * GetHudScale() * dpR * 100.0f / uiW);
                    char posA[24], posB[24];

                    tSideEl->SetClass("pos-top", tPos == 0);
                    tSideEl->SetClass("pos-left", tPos == 1);
                    tSideEl->SetClass("pos-right", tPos == 2);

                    if (tPos == 0) {
                        // Above Main HUD (default): expands cleanly upward, zero overlap with bottom-left chatbox!
                        std::snprintf(posA, sizeof(posA), "%.2f%%", std::clamp(baseX, 1.5f, 78.0f));
                        std::snprintf(posB, sizeof(posB), "%.2f%%", std::clamp(100.0f - baseY + 1.1f, 8.0f, 92.0f));
                        SetPropCached(tSideEl, "tside.l", "left", posA);
                        SetPropCached(tSideEl, "tside.b", "bottom", posB);
                        RemovePropCached(tSideEl, "tside.r", "right");
                        RemovePropCached(tSideEl, "tside.t", "top");
                    } else if (tPos == 1) {
                        // Left of Main HUD
                        float yOff = (tStyle == 1) ? 0.0f : 1.0f;
                        if (baseX >= 17.5f) {
                            std::snprintf(posA, sizeof(posA), "%.2f%%", std::clamp(100.0f - baseX + 1.1f, 2.0f, 84.0f));
                            std::snprintf(posB, sizeof(posB), "%.2f%%", std::clamp(baseY + yOff, 4.0f, 88.0f));
                        } else {
                            std::snprintf(posA, sizeof(posA), "%.2f%%", std::clamp(100.0f - (baseX + 22.0f), 2.0f, 80.0f));
                            std::snprintf(posB, sizeof(posB), "%.2f%%", std::clamp(baseY - 9.5f, 4.0f, 84.0f));
                        }
                        SetPropCached(tSideEl, "tside.r", "right", posA);
                        SetPropCached(tSideEl, "tside.t", "top", posB);
                        RemovePropCached(tSideEl, "tside.l", "left");
                        RemovePropCached(tSideEl, "tside.b", "bottom");
                    } else {
                        // Right of Main HUD
                        float yOff = (tStyle == 1) ? 0.0f : 1.0f;
                        std::snprintf(posA, sizeof(posA), "%.2f%%", std::clamp(baseX + hudWPercent + 1.1f, 4.0f, 76.0f));
                        std::snprintf(posB, sizeof(posB), "%.2f%%", std::clamp(baseY + yOff, 4.0f, 88.0f));
                        SetPropCached(tSideEl, "tside.l", "left", posA);
                        SetPropCached(tSideEl, "tside.t", "top", posB);
                        RemovePropCached(tSideEl, "tside.r", "right");
                        RemovePropCached(tSideEl, "tside.b", "bottom");
                    }
                    SetPropCached(tSideEl, "tside.s", "transform",
                                  lastMainMotionTransform_.empty() ? FormatScaleProp(GetHudScale()) : lastMainMotionTransform_);

                    const char* themeCls = "";
                    const char* kickerTxt = "ISAC // TARGET SCAN";
                    const char* shortRole = Tr("tgt.role.default", "\xE7\x9B\xAE\xE6\xA0\x87");
                    if (ti.kind == TargetKind::Player) {
                        themeCls = " ally";
                        kickerTxt = "SHD // ALLY AGENT";
                        shortRole = Tr("tgt.role.player", "\xE9\x98\x9F\xE5\x8F\x8B AGENT");
                    } else if (ti.kind == TargetKind::Ally) {
                        themeCls = " ally";
                        kickerTxt = "SHD // FRIENDLY UNIT";
                        shortRole = Tr("tgt.role.ally", "\xE5\x8F\x8B\xE5\x86\x9B NPC");
                    } else if (ti.kind == TargetKind::Enemy) {
                        themeCls = " hostile";
                        kickerTxt = "ISAC // HOSTILE TARGET";
                        shortRole = Tr("tgt.role.enemy", "\xE6\x95\x8C\xE5\xAF\xB9 NPC");
                    } else if (ti.kind == TargetKind::Breakable) {
                        themeCls = " breakable";
                        kickerTxt = "ISAC // STRUCTURAL";
                        shortRole = Tr("tgt.role.breakable", "\xE5\x8F\xAF\xE7\xA0\xB4\xE5\x9D\x8F\xE7\x89\xA9");
                    }

                    std::string shortName = ti.displayName;
                    if (shortName.size() > 24) shortName.resize(24);
                    const bool isPlayerTgt = (ti.kind == TargetKind::Player);
                    const bool showArmor = (ti.hasArmor && ti.armor > 0);
                    const int baseHp = (std::max)(1, GetBaseMaxHealth());
                    const float curHpF = static_cast<float>((std::max)(0, ti.health));
                    const float trailHpF = (std::max)(curHpF, ti.trailHealth);
                    const float hpDenom = isPlayerTgt
                                              ? (std::max)(static_cast<float>(baseHp), trailHpF)
                                              : static_cast<float>((std::max)(1, ti.maxHealth));
                    const bool hasOverHp = (isPlayerTgt && !ti.isInvincible && ti.health > baseHp);
                    float hpPct = ti.isInvincible
                                      ? 100.0f
                                      : (hasOverHp
                                             ? std::clamp(static_cast<float>(baseHp) * 100.0f / hpDenom, 0.0f, 100.0f)
                                             : std::clamp(curHpF * 100.0f / hpDenom, 0.0f, 100.0f));
                    float overHpPct = hasOverHp
                                          ? std::clamp((curHpF - static_cast<float>(baseHp)) * 100.0f / hpDenom, 0.0f, 100.0f)
                                          : 0.0f;
                    float trPct = ti.isInvincible
                                      ? 100.0f
                                      : std::clamp(trailHpF * 100.0f / hpDenom, hpPct + overHpPct, 100.0f);
                    char hpPctBuf[24], overHpPctBuf[24], trPctBuf[24], opBuf[48];
                    std::snprintf(hpPctBuf, sizeof(hpPctBuf), "%.1f%%", hpPct);
                    std::snprintf(overHpPctBuf, sizeof(overHpPctBuf), "%.1f%%", overHpPct);
                    std::snprintf(trPctBuf, sizeof(trPctBuf), "%.1f%%", trPct);
                    std::snprintf(opBuf, sizeof(opBuf), "opacity: %.2f; transform: translateX(%.1fdp);",
                                  ti.alpha, ti.slideY * 1.4f);

                    std::string distStr;
                    if (ti.distMeters >= 0.0f && ti.distMeters < 500.0f) {
                        distStr = std::to_string(static_cast<int>(std::lround(ti.distMeters))) + "m";
                    }
                    std::string metaStr;
                    if (ti.playerLevel > 0) {
                        metaStr = "Lv." + std::to_string(ti.playerLevel);
                    }
                    if (!ti.extraMeta.empty()) {
                        if (!metaStr.empty()) metaStr += " · ";
                        metaStr += ti.extraMeta;
                    }
                    const char* hpKey = (ti.kind == TargetKind::Breakable) ? Tr("tgt.hp_durability", "\xE8\x80\x90\xE4\xB9\x85") : "HP";

                    if (tStyle == 1) {
                        // Style 1: Mirrored Vitals Wing (镜像副翼)
                        sideRml += "<div class=\"tcard-wing";
                        sideRml += themeCls;
                        sideRml += "\" style=\"";
                        sideRml += opBuf;
                        sideRml += "\">";
                        if (showArmor) {
                            appendBarcodeArmorHtml(sideRml, ti.armor, ti.maxArmor, isPlayerTgt,
                                                   "tcw-ap-row", "tcw-ap-seg", "tcw-ap-fill", 8, 18);
                        } else {
                            sideRml += "<div class=\"tcw-top-kicker\">";
                            sideRml += kickerTxt;
                            sideRml += "</div>";
                        }
                        if (ti.hasHealth) {
                            sideRml += "<div class=\"tcw-hp-track\"><div class=\"tcd-hp-trail\" style=\"width: ";
                            sideRml += trPctBuf;
                            sideRml += ";\"></div><div class=\"tcw-hp-fill";
                            if (ti.isInvincible) sideRml += " inv";
                            sideRml += "\" style=\"width: ";
                            sideRml += hpPctBuf;
                            sideRml += ";\"></div>";
                            if (hasOverHp) {
                                sideRml += "<div class=\"tcw-hp-over\" style=\"left: ";
                                sideRml += hpPctBuf;
                                sideRml += "; width: ";
                                sideRml += overHpPctBuf;
                                sideRml += ";\"></div>";
                            }
                            sideRml += "</div>";
                        }
                        sideRml += "<div class=\"tcw-tile glass-tile\"><img class=\"frosted-bg\" src=\"$backdrop_blur\" />";
                        sideRml += "<div class=\"tcw-brk tl\"></div><div class=\"tcw-brk bl\"></div><div class=\"tcw-tile-inner\"><div>";
                        sideRml += "<div class=\"tcw-top\"><span class=\"tcw-role\"><span class=\"tcd-dm\"></span>";
                        sideRml += shortRole;
                        sideRml += "</span><span class=\"tcw-right-meta\">";
                        const char* deadTxt = (ti.kind == TargetKind::Breakable)
                                                  ? Tr("tgt.broken", "\xE5\xB7\xB2\xE7\xA0\xB4\xE5\x9D\x8F")
                                                  : Tr("tgt.killed", "\xE5\xB7\xB2\xE5\x87\xBB\xE6\x9D\x80");
                        std::string pctLabel;
                        if (ti.hasHealth) {
                            if (ti.isInvincible) pctLabel = "INV";
                            else if (ti.killed) pctLabel = deadTxt;
                            else if (!isPlayerTgt) pctLabel = std::to_string(static_cast<int>(std::lround(hpPct))) + "%";
                        }
                        if (!distStr.empty()) {
                            sideRml += distStr;
                            if (!pctLabel.empty()) sideRml += " · ";
                        }
                        sideRml += pctLabel;
                        sideRml += "</span></div><div class=\"tcw-name\">" + EscapeRml(shortName) + "</div></div>";
                        sideRml += "<div class=\"tcw-bot\"><div class=\"tcd-nums\">";
                        if (ti.hasHealth) {
                            sideRml += "<div class=\"tcd-kv\"><span class=\"tcd-k\">";
                            sideRml += hpKey;
                            sideRml += "</span><span class=\"tcd-v\">";
                            if (ti.isInvincible) sideRml += "INV";
                            else if (isPlayerTgt) sideRml += std::to_string(ti.health);
                            else sideRml += std::to_string(ti.health) + "/" + std::to_string(ti.maxHealth);
                            sideRml += "</span></div>";
                        }
                        if (showArmor) {
                            sideRml += "<div class=\"tcd-kv\"><span class=\"tcd-k\">AP</span><span class=\"tcd-v ap\">" +
                                       std::to_string(ti.armor) + "</span></div>";
                        }
                        sideRml += "</div>";
                        if (!metaStr.empty()) {
                            sideRml += "<span class=\"tcd-meta\">" + EscapeRml(metaStr) + "</span>";
                        }
                        sideRml += "</div></div></div>";
                        if (!ti.tags.empty()) {
                            sideRml += "<div class=\"tcd-tags\">";
                            for (const auto& tg : ti.tags) {
                                sideRml += "<span class=\"tcd-chip\">" + EscapeRml(tg) + "</span>";
                            }
                            sideRml += "</div>";
                        }
                        sideRml += "</div>";
                    } else {
                        // Style 0 (Default): Tactical Dossier Card (战术档案)
                        sideRml += "<div class=\"tcard-dossier glass-tile";
                        sideRml += themeCls;
                        sideRml += "\" style=\"";
                        sideRml += opBuf;
                        sideRml += "\"><img class=\"frosted-bg\" src=\"$backdrop_blur\" /><div class=\"tcard-dossier-body\">";
                        sideRml += "<div class=\"tcd-top\"><div class=\"tcd-kicker\"><div class=\"tcd-dm\"></div><span>";
                        sideRml += kickerTxt;
                        sideRml += "</span></div>";
                        if (!distStr.empty()) {
                            sideRml += "<span class=\"tcd-dist\">" + distStr + "</span>";
                        }
                        sideRml += "</div>";

                        sideRml += "<div class=\"tcd-name-row\"><span class=\"tcd-name\">" + EscapeRml(shortName) + "</span>";
                        if (ti.hasHealth && (ti.isInvincible || ti.killed || !isPlayerTgt)) {
                            const char* deadTxt = (ti.kind == TargetKind::Breakable)
                                                      ? Tr("tgt.broken", "\xE5\xB7\xB2\xE7\xA0\xB4\xE5\x9D\x8F")
                                                      : Tr("tgt.killed", "\xE5\xB7\xB2\xE5\x87\xBB\xE6\x9D\x80");
                            sideRml += ti.killed ? "<span class=\"tcd-pct dead\">" : "<span class=\"tcd-pct\">";
                            sideRml += ti.isInvincible ? "INV"
                                       : (ti.killed ? deadTxt
                                                    : (std::to_string(static_cast<int>(std::lround(hpPct))) + "%"));
                            sideRml += "</span>";
                        }
                        sideRml += "</div>";

                        if (showArmor) {
                            appendBarcodeArmorHtml(sideRml, ti.armor, ti.maxArmor, isPlayerTgt,
                                                   "tcd-ap-row", "tcd-ap-seg", "tcd-ap-fill", 6, 18);
                        }

                        if (ti.hasHealth) {
                            sideRml += "<div class=\"tcd-hp-track\"><div class=\"tcd-hp-trail\" style=\"width: ";
                            sideRml += trPctBuf;
                            sideRml += ";\"></div><div class=\"tcd-hp-fill";
                            if (ti.isInvincible) sideRml += " inv";
                            sideRml += "\" style=\"width: ";
                            sideRml += hpPctBuf;
                            sideRml += ";\"></div>";
                            if (hasOverHp) {
                                sideRml += "<div class=\"tcd-hp-over\" style=\"left: ";
                                sideRml += hpPctBuf;
                                sideRml += "; width: ";
                                sideRml += overHpPctBuf;
                                sideRml += ";\"></div>";
                            }
                            sideRml += "<div class=\"tcd-hp-cap\"></div></div>";
                        }

                        sideRml += "<div class=\"tcd-stats-row\"><div class=\"tcd-nums\">";
                        if (ti.hasHealth) {
                            sideRml += "<div class=\"tcd-kv\"><span class=\"tcd-k\">";
                            sideRml += hpKey;
                            sideRml += "</span><span class=\"tcd-v\">";
                            if (ti.isInvincible) sideRml += "INV";
                            else if (isPlayerTgt) sideRml += std::to_string(ti.health);
                            else sideRml += std::to_string(ti.health) + " / " + std::to_string(ti.maxHealth);
                            sideRml += "</span></div>";
                        }
                        if (showArmor) {
                            sideRml += "<div class=\"tcd-kv\"><span class=\"tcd-k\">AP</span><span class=\"tcd-v ap\">" +
                                       std::to_string(ti.armor) + "</span></div>";
                        }
                        sideRml += "</div>";
                        if (!metaStr.empty()) {
                            sideRml += "<span class=\"tcd-meta\">" + EscapeRml(metaStr) + "</span>";
                        }
                        sideRml += "</div>";

                        if (!ti.tags.empty()) {
                            sideRml += "<div class=\"tcd-tags\">";
                            for (const auto& tg : ti.tags) {
                                sideRml += "<span class=\"tcd-chip\">" + EscapeRml(tg) + "</span>";
                            }
                            sideRml += "</div>";
                        }
                        sideRml += "</div></div>";
                    }
                }
            }
            if (sideRml != lastTargetSideRml_) {
                tSideEl->SetInnerRML(sideRml);
                lastTargetSideRml_ = std::move(sideRml);
            }
        }

        // Row 3: ISAC Objectives (Map timers / wave targets)
        if (IsIsacEnabled()) {
            const auto& objs = IsacRouter::Instance().GetObjectives();
            for (const auto& o : objs) {
                rml += "<div class=\"tl-obj-item\"><span class=\"tl-obj-text\">" + EscapeRml(o.text) + "</span></div>";
            }
        }

        // Row 4: HUD_PRINTNOTIFY Tactical Notification Stream (2 Styles: 0=Icon Classified A, 1=Compact Tag Ticker C)
        if (IsNotifyEnabled()) {
            const int nStyle = GetNotifyStyle();
            const auto& notifies = SystemUiRouter::Instance().GetNotifies();
            for (const auto& n : notifies) {
                if (n.alpha <= 0.01f) continue;
                const NotifyStyleMeta nm = ClassifyNotifyKind(n.text);
                char styBuf[80];
                std::snprintf(styBuf, sizeof(styBuf), "opacity: %.2f; transform: translateX(%.1fdp);", n.alpha, n.slideX);
                if (nStyle == 1) {
                    rml += "<div class=\"tl-notify-tag-row ";
                    rml += nm.cls;
                    rml += "\" style=\"";
                    rml += styBuf;
                    rml += "\"><span class=\"tl-ntag\">";
                    rml += nm.tag;
                    rml += "</span><span class=\"tl-ntag-text\">" + EscapeRml(n.text) + "</span>";
                    if (n.repeatCount > 1) {
                        rml += "<span class=\"notify-count\">x" + std::to_string(n.repeatCount) + "</span>";
                    }
                    rml += "</div>";
                } else {
                    rml += "<div class=\"tl-notify-item ";
                    rml += nm.cls;
                    rml += "\" style=\"";
                    rml += styBuf;
                    rml += "\"><img class=\"tl-notify-ico\" src=\"";
                    rml += nm.icon;
                    rml += "\" /><span class=\"tl-notify-text\">" + EscapeRml(n.text) + "</span>";
                    if (n.repeatCount > 1) {
                        rml += "<span class=\"notify-count\">x" + std::to_string(n.repeatCount) + "</span>";
                    }
                    rml += "</div>";
                }
            }
        }

        rml += "</div>";
        if (rml != lastRadarInfoRml_) {
            railEl->SetInnerRML(rml);
            lastRadarInfoRml_ = std::move(rml);
        }
    }

    // 2c. Upper-Center Holographic Alert (HUD_PRINTCENTER - 2 Styles: 0=Dual-Rule Sweep A, 1=Minimal Projection C)
    if (Rml::Element* ctrEl = overlayDoc_->GetElementById("center-print-slot")) {
        char cxBuf[24], cyBuf[24];
        std::snprintf(cxBuf, sizeof(cxBuf), "%.2f%%", GetCenterXPercent());
        std::snprintf(cyBuf, sizeof(cyBuf), "%.2f%%", GetCenterYPercent());
        SetPropCached(ctrEl, "ctr.l", "left", cxBuf);
        SetPropCached(ctrEl, "ctr.t", "top", cyBuf);
        SetPropCached(ctrEl, "ctr.s", "transform", centerScaleStr);

        std::string rml;
        if (IsCenterPrintEnabled()) {
            const auto& cp = SystemUiRouter::Instance().GetCenterPrint();
            if (cp.active && cp.alpha > 0.01f && !cp.lines.empty()) {
                const char* kindCls = ClassifyCenterKind(cp.lines);
                const int cStyle = GetCenterPrintStyle();
                if (cStyle == 0) {
                    // Style A: Dual-Rule Mission / Area Sweep Banner
                    float age = static_cast<float>((std::max)(0.0, hs.elapsedTime - cp.bornAt));
                    float inT = std::clamp(age / 0.16f, 0.0f, 1.0f);
                    float inv = 1.0f - inT;
                    float scaleX = 0.78f + 0.22f * (1.0f - inv * inv * inv);
                    char styBuf[112];
                    std::snprintf(styBuf, sizeof(styBuf),
                                  "opacity: %.2f; transform: translateY(%.1fdp) scaleX(%.3f);",
                                  cp.alpha, cp.slideY, scaleX);
                    std::string sweepHtml;
                    if (age >= 0.04f && age <= 0.44f) {
                        float st = (age - 0.04f) / 0.40f;
                        float sx = -100.0f + (1.0f - (1.0f - st) * (1.0f - st)) * 720.0f;
                        float sop = std::sin(st * 3.14159f) * 0.85f;
                        char sb[96];
                        std::snprintf(sb, sizeof(sb), "opacity: %.2f; transform: translateX(%.1fdp);", sop, sx);
                        sweepHtml = (std::strcmp(kindCls, "danger") == 0)
                                        ? "<div class=\"shd-sweep-beam red\" style=\""
                                        : "<div class=\"shd-sweep-beam\" style=\"";
                        sweepHtml += sb;
                        sweepHtml += "\"></div>";
                    }
                    const char* kicker = (std::strcmp(kindCls, "danger") == 0)
                                             ? "ISAC // PRIORITY ALERT"
                                             : ((std::strcmp(kindCls, "info") == 0) ? "SHD // SYSTEM NOTICE" : "ISAC // FIELD UPDATE");
                    rml += "<div class=\"center-card glass-tile";
                    if (kindCls[0]) { rml += " "; rml += kindCls; }
                    rml += "\" style=\"";
                    rml += styBuf;
                    rml += "\"><img class=\"frosted-bg\" src=\"$backdrop_blur\" />" + sweepHtml + "<div class=\"center-inner\">";
                    rml += "<div class=\"center-kicker\">";
                    rml += kicker;
                    rml += "</div>";
                    for (size_t i = 0; i < cp.lines.size(); ++i) {
                        rml += (i == 0) ? "<div class=\"center-line primary\">" : "<div class=\"center-line\">";
                        rml += EscapeRml(cp.lines[i]) + "</div>";
                    }
                    rml += "</div></div>";
                } else {
                    // Style C (Default): Ultra-Minimal Diegetic Single-Strip Holographic Projection
                    char styBuf[80];
                    std::snprintf(styBuf, sizeof(styBuf), "opacity: %.2f; transform: translateY(%.1fdp);", cp.alpha, cp.slideY);
                    rml += "<div class=\"center-min-wrap\" style=\"";
                    rml += styBuf;
                    rml += "\"><div class=\"center-min-strip";
                    if (kindCls[0]) { rml += " "; rml += kindCls; }
                    rml += "\"><div class=\"center-min-dm\"></div><span class=\"center-min-main\">" +
                           EscapeRml(cp.lines[0]) + "</span>";
                    if (cp.lines.size() > 1) {
                        std::string sub;
                        for (size_t i = 1; i < cp.lines.size(); ++i) {
                            if (i > 1) sub += "  |  ";
                            sub += cp.lines[i];
                        }
                        rml += "<span class=\"center-min-sub\">" + EscapeRml(sub) + "</span>";
                    }
                    rml += "</div></div>";
                }
            }
        }
        if (rml != lastCenterRml_) {
            ctrEl->SetInnerRML(rml);
            lastCenterRml_ = std::move(rml);
        }
    }

    // 2d. Mid-Left Division 2 Interactive CTextMenu (2 Styles: 0=2D 列表, 1=3D 显示 [default])
    if (Rml::Element* tmEl = overlayDoc_->GetElementById("textmenu-slot")) {
        char mxBuf[24], myBuf[24];
        std::snprintf(mxBuf, sizeof(mxBuf), "%.2f%%", GetTextMenuXPercent());
        std::snprintf(myBuf, sizeof(myBuf), "%.2f%%", GetTextMenuYPercent());
        SetPropCached(tmEl, "tm.l", "left", mxBuf);
        SetPropCached(tmEl, "tm.t", "top", myBuf);
        SetPropCached(tmEl, "tm.s", "transform", menuScaleStr);

        std::string rml;
        if (IsTextMenuEnabled()) {
            const auto& tm = SystemUiRouter::Instance().GetTextMenu();
            if (tm.visible && tm.alpha > 0.01f && (!tm.title.empty() || !tm.subtitle.empty() || !tm.lines.empty())) {
                const int mStyle = GetTextMenuStyle();
                auto appendSpans = [&](const std::vector<TextMenuSpan>& spans) {
                    for (const auto& sp : spans) {
                        std::string cls = "mc-w";
                        if (sp.color == 'y') cls = "mc-y";
                        else if (sp.color == 'r') cls = "mc-r";
                        else if (sp.color == 'd') cls = "mc-d";
                        rml += "<span class=\"" + cls + "\">" + EscapeRml(sp.text) + "</span>";
                    }
                };
                auto appendRows = [&]() {
                    for (const auto& ln : tm.lines) {
                        if (ln.isBlank) {
                            rml += "<div class=\"tmenu-gap\"></div>";
                            continue;
                        }
                        if (ln.slotNum >= 1 && ln.slotNum <= 10) {
                            std::string rowCls = "tmenu-row";
                            if (!ln.selectable) rowCls += " disabled";
                            else if (ln.slotNum == 10) rowCls += " exit";
                            else if (ln.isExitOrNav) rowCls += " nav";

                            int dispDigit = (ln.slotNum == 10) ? 0 : ln.slotNum;
                            if (ln.selectable) {
                                rml += "<div id=\"tmenu-slot-" + std::to_string(ln.slotNum) + "\" class=\"" + rowCls + "\"><div class=\"tmenu-left\">";
                            } else {
                                rml += "<div class=\"" + rowCls + "\"><div class=\"tmenu-left\">";
                            }
                            rml += "<span class=\"tmenu-key\">" + std::to_string(dispDigit) + "</span>";
                            rml += "<span class=\"tmenu-text\">";
                            appendSpans(ln.spans);
                            rml += "</span></div>";
                            if (!ln.rightSpans.empty()) {
                                rml += "<div class=\"tmenu-right\">";
                                appendSpans(ln.rightSpans);
                                rml += "</div>";
                            }
                            rml += "</div>";
                        } else {
                            rml += "<div class=\"tmenu-row info\"><span class=\"tmenu-text\">";
                            appendSpans(ln.spans);
                            rml += "</span></div>";
                        }
                    }
                };

                if (mStyle == 1) {
                    // Style 1 (Default): Lightweight 3D Diegetic Holographic Floating Strip List
                    // Bake perspective + rotateY directly into inline transform so translateX never overrides 3D tilt!
                    char styBuf[144];
                    std::snprintf(styBuf, sizeof(styBuf),
                                  "opacity: %.2f; transform: perspective(1050dp) translateX(%.1fdp) rotateY(7deg);",
                                  tm.alpha, tm.slideX);
                    rml += "<div class=\"tmenu-strip-wrap\" style=\"";
                    rml += styBuf;
                    rml += "\">";
                    if (!tm.title.empty() || !tm.subtitle.empty() || !tm.pageTag.empty()) {
                        rml += "<div class=\"tmenu-strip-head\">";
                        rml += "<div class=\"tmenu-title-row\"><span class=\"tmenu-strip-title\">" + EscapeRml(tm.title) + "</span>";
                        if (!tm.pageTag.empty()) {
                            rml += "<span class=\"tmenu-page-pill\">" + EscapeRml(tm.pageTag) + "</span>";
                        }
                        rml += "</div>";
                        if (!tm.subtitle.empty()) {
                            rml += "<div class=\"tmenu-subtitle\">" + EscapeRml(tm.subtitle) + "</div>";
                        }
                        rml += "</div>";
                    }
                    rml += "<div class=\"tmenu-list\">";
                    appendRows();
                    rml += "</div><div class=\"tmenu-footer\">" + TrStr("tmenu.footer", "\xE6\x95\xB0\xE5\xAD\x97\xE9\x94\xAE 1-9/0 \xC2\xB7 \xE6\x8C\x89\xE4\xBD\x8F Alt \xE9\xBC\xA0\xE6\xA0\x87\xE7\x82\xB9\xE9\x80\x89") + "</div></div>";
                } else {
                    // Style 0: 2D Frosted Terminal List
                    char styBuf[80];
                    std::snprintf(styBuf, sizeof(styBuf), "opacity: %.2f; transform: translateX(%.1fdp);", tm.alpha, tm.slideX);
                    rml += "<div class=\"tmenu-card glass-tile\" style=\"";
                    rml += styBuf;
                    rml += "\"><img class=\"frosted-bg\" src=\"$backdrop_blur\" /><div class=\"tmenu-stripe\"></div><div class=\"tmenu-body\">";
                    rml += "<div class=\"tmenu-header\"><div class=\"tmenu-kicker\"><div class=\"isac-diamond\"></div><span>SHD // COMMAND TERMINAL</span></div>";
                    if (!tm.title.empty() || !tm.pageTag.empty()) {
                        rml += "<div class=\"tmenu-title-row\"><span class=\"tmenu-title\">" + EscapeRml(tm.title) + "</span>";
                        if (!tm.pageTag.empty()) {
                            rml += "<span class=\"tmenu-page-pill\">" + EscapeRml(tm.pageTag) + "</span>";
                        }
                        rml += "</div>";
                    }
                    if (!tm.subtitle.empty()) {
                        rml += "<div class=\"tmenu-subtitle\">" + EscapeRml(tm.subtitle) + "</div>";
                    }
                    rml += "</div><div class=\"tmenu-list\">";
                    appendRows();
                    rml += "</div><div class=\"tmenu-footer\">" + TrStr("tmenu.footer", "\xE6\x95\xB0\xE5\xAD\x97\xE9\x94\xAE 1-9/0 \xC2\xB7 \xE6\x8C\x89\xE4\xBD\x8F Alt \xE9\xBC\xA0\xE6\xA0\x87\xE7\x82\xB9\xE9\x80\x89") + "</div>";
                    rml += "</div></div>";
                }
            }
        }
        if (rml != lastTextMenuRml_) {
            tmEl->SetInnerRML(rml);
            lastTextMenuRml_ = std::move(rml);
            tmenuHoverSlot_ = 0;
        }
    }

    // 2e. Mid-Left Division 2 Squad Vote Card (VoteMenu / EndVote, Bug #3 Plan A)
    if (Rml::Element* voteEl = overlayDoc_->GetElementById("vote-slot")) {
        char vxBuf[24], vyBuf[24];
        std::snprintf(vxBuf, sizeof(vxBuf), "%.2f%%", GetVoteXPercent());
        std::snprintf(vyBuf, sizeof(vyBuf), "%.2f%%", GetVoteYPercent());
        SetPropCached(voteEl, "vote.l", "left", vxBuf);
        SetPropCached(voteEl, "vote.t", "top", vyBuf);
        SetPropCached(voteEl, "vote.s", "transform", voteScaleStr);
        std::string rml;
        if (IsVoteEnabled()) {
            const auto& vs = SystemUiRouter::Instance().GetVoteState();
            if (vs.visible && vs.alpha > 0.01f && !vs.prompt.empty()) {
                char vSty[80];
                std::snprintf(vSty, sizeof(vSty), "opacity: %.2f; transform: translateX(%.1fdp);", vs.alpha, vs.slideX);
                rml += "<div class=\"vote-card glass-tile\" style=\"";
                rml += vSty;
                rml += "\"><img class=\"frosted-bg\" src=\"$backdrop_blur\" /><div class=\"vote-stripe\"></div>";
                // Division 2 SHD orange horizontal scan sweep on vote pop-in (0.0s .. 0.34s)
                const float vAge = static_cast<float>(hs.elapsedTime - vs.bornAt);
                if (vAge >= 0.0f && vAge < 0.34f) {
                    const float st = vAge / 0.34f;
                    const float se = 1.0f - (1.0f - st) * (1.0f - st);
                    const float leftPct = -28.0f + se * 140.0f;
                    const float bOp = (st < 0.25f) ? (st / 0.25f) : (1.0f - (st - 0.25f) / 0.75f);
                    char swSty[64];
                    std::snprintf(swSty, sizeof(swSty), "left: %.1f%%; opacity: %.2f;", leftPct, std::clamp(bOp * 0.90f, 0.0f, 1.0f));
                    rml += "<div class=\"shd-sweep-beam\" style=\"";
                    rml += swSty;
                    rml += "\"></div>";
                }
                rml += "<div class=\"vote-body\">";
                rml += "<div class=\"vote-kicker\"><div class=\"isac-diamond\"></div><span>SHD // SQUAD VOTE</span></div>";
                rml += "<div class=\"vote-prompt\">" + EscapeRml(vs.prompt) + "</div>";
                rml += "<div class=\"vote-actions\">";
                const std::string yesCls = (vs.castChoice == 1) ? "vote-btn yes confirmed" : "vote-btn yes";
                const std::string noCls = (vs.castChoice == 2) ? "vote-btn no confirmed" : "vote-btn no";
                rml += "<div id=\"vote-btn-yes\" class=\"" + yesCls + "\"><span class=\"vote-key\">1</span><span class=\"vote-lbl\">" +
                       EscapeRml(vs.yesLabel) + "</span></div>";
                rml += "<div id=\"vote-btn-no\" class=\"" + noCls + "\"><span class=\"vote-key\">2</span><span class=\"vote-lbl\">" +
                       EscapeRml(vs.noLabel) + "</span></div>";
                rml += "</div>";
                rml += "<div class=\"vote-foot\">" + TrStr("vote.footer", "\xE6\x95\xB0\xE5\xAD\x97\xE9\x94\xAE 1 / 2 \xC2\xB7 \xE6\x8C\x89\xE4\xBD\x8F Alt \xE9\xBC\xA0\xE6\xA0\x87\xE7\x82\xB9\xE9\x80\x89") + "</div>";
                rml += "</div>";
                // Subtle bottom countdown progress bar
                if (vs.expireAt > vs.bornAt) {
                    const double totalDur = (std::max)(1.0, vs.expireAt - vs.bornAt);
                    const float remPct = std::clamp(static_cast<float>((vs.expireAt - hs.elapsedTime) / totalDur) * 100.0f, 0.0f, 100.0f);
                    char tmSty[32];
                    std::snprintf(tmSty, sizeof(tmSty), "width: %.1f%%;", remPct);
                    rml += "<div class=\"vote-timer-track\"><div class=\"vote-timer-fill\" style=\"";
                    rml += tmSty;
                    rml += "\"></div></div>";
                }
                rml += "</div>";
            }
        }
        if (rml != lastVoteRml_) {
            voteEl->SetInnerRML(rml);
            lastVoteRml_ = std::move(rml);
            voteHoverBtn_ = 0;
        }
    }

    // 2g. Bottom-Center AGENT DOWN (Dead) & ISAC Spectator Feed Tactical Strip (Redesigned Wide Layout)
    if (Rml::Element* dsEl = overlayDoc_->GetElementById("downed-spec-slot")) {
        SetPropCached(dsEl, "ds.s", "transform", ovScaleStr);
        std::string rml;
        const bool sbBlocking = ScoreboardTracker::Instance().IsVisible();
        const bool showDownedSpec = IsSpecHudEnabled() && hs.inGame && !hs.intermission && !sbBlocking &&
                                    !ConfigMenu::Instance().IsDragMode();
        if (showDownedSpec) {
            if (hs.spectator) {
                const char* modeLbl = Tr("spec.mode.roam", "\xE8\x87\xAA\xE7\x94\xB1\xE8\xA7\x86\xE8\xA7\x92");
                if (hs.spectatorMode == 1) modeLbl = Tr("spec.mode.locked", "\xE9\x94\x81\xE5\xAE\x9A\xE8\xBF\xBD\xE8\xB8\xAA");
                else if (hs.spectatorMode == 2) modeLbl = Tr("spec.mode.chase", "\xE8\x87\xAA\xE7\x94\xB1\xE8\xBF\xBD\xE8\xB8\xAA");
                else if (hs.spectatorMode == 4) modeLbl = Tr("spec.mode.ineye", "\xE7\xAC\xAC\xE4\xB8\x80\xE4\xBA\xBA\xE7\xA7\xB0");
                else if (hs.spectatorMode == 5 || hs.spectatorMode == 6) modeLbl = Tr("spec.mode.map", "\xE6\x88\x98\xE6\x9C\xAF\xE4\xBF\xAF\xE7\x9E\xB0");

                std::string obsName;
                int obsHp = 0, obsAp = 0;
                bool obsDead = false;
                const bool hasTarget = WorldTracker::Instance().GetPlayerVitalsByIndex(hs.spectatorTarget, obsName, obsHp, obsAp, obsDead);

                rml += "<div class=\"ds-wrap\"><div class=\"ds-kicker-bar\">";
                rml += "<div class=\"ds-kicker-grp\"><div class=\"ds-dm\"></div><span class=\"ds-kicker\">ISAC // SPECTATOR FEED</span></div>";
                rml += "<span class=\"ds-mode-pill\">" + EscapeRml(modeLbl) + "</span></div>";
                rml += "<div class=\"ds-card\">";
                if (IsBlurEnabled()) {
                    rml += "<img class=\"frosted-bg\" src=\"$backdrop_blur\" /><div class=\"ds-scrim\"></div>";
                }
                rml += "<div class=\"ds-edge-left\"></div><div class=\"ds-edge-top\"></div><div class=\"ds-edge-bot\"></div><div class=\"ds-inner\">";
                rml += "<div class=\"ds-main-row\"><div class=\"ds-left-col\">";
                rml += "<div class=\"ds-spec-kicker\">" +
                       EscapeRml(hasTarget ? Tr("spec.observing", "\xE6\xAD\xA3\xE5\x9C\xA8\xE8\xA7\x82\xE6\x88\x98\xE7\x89\xB9\xE5\xB7\xA5")
                                           : Tr("spec.freecam", "\xE8\xA7\x82\xE6\x88\x98\xE6\xA8\xA1\xE5\xBC\x8F")) + "</div>";
                rml += "<div class=\"ds-title\">" + EscapeRml(hasTarget ? obsName : std::string("FREE CAMERA")) + "</div>";
                rml += "</div>";
                if (hasTarget) {
                    const int baseHp = GetBaseMaxHealth();
                    const int baseAp = GetBaseMaxArmor();
                    const bool isDead = (obsDead || obsHp <= 0);
                    const bool isLowHp = (!isDead && obsHp * 100 <= baseHp * 25);
                    const bool isOverHp = (!isDead && obsHp > baseHp);
                    const float curHp = isDead ? 0.0f : static_cast<float>((std::max)(0, obsHp));
                    const float curAp = isDead ? 0.0f : static_cast<float>((std::max)(0, obsAp));

                    // Main-HUD style segmented armor bar (10 white base + live-elastic cyan barcode bonus bars)
                    constexpr int kBaseSegs = 10;
                    constexpr int kMaxBonusSegs = 16;
                    const float apStep = static_cast<float>(baseAp) / static_cast<float>(kBaseSegs);
                    const float curOverAp = (std::max)(0.0f, curAp - static_cast<float>(baseAp));
                    int bonusSegs = 0;
                    float bonusStep = apStep;
                    if (curOverAp > 0.01f) {
                        float exactBars = 0.0f;
                        const float tier1 = 10.0f * apStep;
                        const float tier2 = 34.0f * apStep;
                        if (curOverAp <= tier1) {
                            exactBars = curOverAp / apStep;
                        } else if (curOverAp <= tier2) {
                            exactBars = 10.0f + (curOverAp - tier1) / (4.0f * apStep);
                        } else {
                            exactBars = 16.0f;
                        }
                        bonusSegs = std::clamp(static_cast<int>(std::lround(exactBars)), 1, kMaxBonusSegs);
                        bonusStep = curOverAp / static_cast<float>(bonusSegs);
                    }
                    const int totalApSegs = kBaseSegs + bonusSegs;
                    std::string apRowCls = "ds-sp-ap-row";
                    if (totalApSegs > 18) apRowCls += " barcode";
                    else if (totalApSegs > 12) apRowCls += " dense";

                    rml += "<div class=\"ds-sp-vitals\">";
                    rml += "<div class=\"" + apRowCls + "\">";
                    for (int i = 0; i < totalApSegs; ++i) {
                        const bool isBonus = (i >= kBaseSegs);
                        float fillPct = 0.0f;
                        if (!isDead) {
                            if (!isBonus) {
                                const float segStart = static_cast<float>(i) * apStep;
                                fillPct = std::clamp((curAp - segStart) / apStep, 0.0f, 1.0f) * 100.0f;
                            } else {
                                const float segStart = static_cast<float>(i - kBaseSegs) * bonusStep;
                                fillPct = std::clamp((curOverAp - segStart) / bonusStep, 0.0f, 1.0f) * 100.0f;
                            }
                        }
                        if (fillPct >= 99.5f) {
                            rml += isBonus ? "<div class=\"ds-sp-ap-seg full-over\"></div>"
                                           : "<div class=\"ds-sp-ap-seg full\"></div>";
                        } else if (fillPct <= 0.5f) {
                            rml += "<div class=\"ds-sp-ap-seg\"></div>";
                        } else {
                            char wbuf[20];
                            std::snprintf(wbuf, sizeof(wbuf), "%.0f%%", fillPct);
                            rml += "<div class=\"ds-sp-ap-seg\"><div class=\"ds-sp-ap-fill";
                            if (isBonus) rml += " over";
                            rml += "\" style=\"width: ";
                            rml += wbuf;
                            rml += ";\"></div></div>";
                        }
                    }
                    rml += "</div>";

                    // Main-HUD style orange HP bar + emerald over-health extension (dynamic ceiling max(baseHp, curHp))
                    rml += "<div class=\"ds-sp-hp-track\">";
                    if (!isDead) {
                        if (isOverHp) {
                            const float basePct = std::clamp(static_cast<float>(baseHp) * 100.0f / curHp, 0.0f, 100.0f);
                            const float overPct = std::clamp((curHp - static_cast<float>(baseHp)) * 100.0f / curHp, 0.0f, 100.0f);
                            char bbuf[128], obuf[128];
                            std::snprintf(bbuf, sizeof(bbuf), "<div class=\"ds-sp-hp-fill\" style=\"width: %.1f%%;\"></div>", basePct);
                            std::snprintf(obuf, sizeof(obuf), "<div class=\"ds-sp-hp-over\" style=\"left: %.1f%%; width: %.1f%%;\"></div>", basePct, overPct);
                            rml += bbuf;
                            rml += obuf;
                        } else {
                            const float hpPct = std::clamp(curHp * 100.0f / static_cast<float>(baseHp), 0.0f, 100.0f);
                            char hbuf[128];
                            std::snprintf(hbuf, sizeof(hbuf), "<div class=\"ds-sp-hp-fill%s\" style=\"width: %.1f%%;\"></div>",
                                          isLowHp ? " low" : "", hpPct);
                            rml += hbuf;
                        }
                    }
                    rml += "</div>";

                    // Numeric HP / AP telemetry cells beneath the bars
                    const char* hpValCls = (isDead || isLowHp) ? " low" : (isOverHp ? " over" : "");
                    const char* apValCls = (obsAp <= 0 || isDead) ? " empty" : "";
                    rml += "<div class=\"ds-sp-nums\">";
                    rml += "<div class=\"ds-sp-cell\"><span class=\"ds-sp-lbl\">HP</span><span class=\"ds-sp-hp-val";
                    rml += hpValCls;
                    rml += "\">" + (isDead ? std::string("DOWN") : std::to_string(obsHp)) + "</span></div>";
                    rml += "<div class=\"ds-sp-cell\"><span class=\"ds-sp-lbl\">AP</span><span class=\"ds-sp-ap-val";
                    rml += apValCls;
                    rml += "\">" + std::to_string(isDead ? 0 : obsAp) + "</span></div>";
                    rml += "</div></div>";
                }
                rml += "</div><div class=\"ds-divider\"></div><div class=\"ds-foot-row\">";
                rml += "<div class=\"ds-hints-grp\"><span class=\"ds-keycap\">" +
                       EscapeRml(Tr("ds.key.lr", "\xE5\xB7\xA6/\xE5\x8F\xB3\xE9\x94\xAE")) + "</span><span>" +
                       EscapeRml(Tr("ds.hint.switch", "\xE5\x88\x87\xE6\x8D\xA2\xE7\x9B\xAE\xE6\xA0\x87")) + "</span></div>";
                rml += "<div class=\"ds-hints-grp\"><span class=\"ds-keycap\">" +
                       EscapeRml(Tr("ds.key.space", "\xE7\xA9\xBA\xE6\xA0\xBC")) + "</span><span>" +
                       EscapeRml(Tr("ds.hint.cam", "\xE5\x88\x87\xE6\x8D\xA2\xE8\xA7\x86\xE8\xA7\x92\xE6\xA8\xA1\xE5\xBC\x8F")) + "</span></div>";
                rml += "</div></div></div></div>";
            } else if (hs.health <= 0) {
                if (localDiedAt_ < 0.0) {
                    localDiedAt_ = hs.elapsedTime;
                }
                const auto& ld = SystemUiRouter::Instance().GetLastLocalDeath();
                std::string causeText;
                double refDiedAt = localDiedAt_;
                if (ld.valid && (hs.elapsedTime - ld.diedAt) < 180.0) {
                    refDiedAt = ld.diedAt;
                    if (!ld.killerName.empty()) {
                        causeText = ld.killerName + " (" + ld.causeLabel + ")";
                    } else {
                        causeText = ld.causeLabel;
                    }
                }
                const int downSec = (std::max)(0, static_cast<int>(hs.elapsedTime - refDiedAt));
                char tmBuf[32];
                std::snprintf(tmBuf, sizeof(tmBuf), "SIGNAL LOST · %02d:%02d", (downSec / 60) % 60, downSec % 60);

                // Exact UV-cropped seamless scrolling ECG inside 138dp box (ZERO overflow possible!)
                const int ux = std::clamp(static_cast<int>(std::fmod(hs.elapsedTime * 92.0, 255.0)) + 1, 1, 255);
                const int w1px = 256 - ux;
                const int w2px = ux;
                const float w1dp = 138.0f * (static_cast<float>(w1px) / 256.0f);
                const float w2dp = 138.0f - w1dp;
                char ecgImg1[112], ecgImg2[112];
                std::snprintf(ecgImg1, sizeof(ecgImg1),
                              "<img class=\"ds-ecg-img\" src=\"../icons/ecg_wave.tga\" rect=\"%d 0 %d 64\" style=\"width: %.1fdp;\" />",
                              ux, w1px, w1dp);
                std::snprintf(ecgImg2, sizeof(ecgImg2),
                              "<img class=\"ds-ecg-img\" src=\"../icons/ecg_wave.tga\" rect=\"0 0 %d 64\" style=\"width: %.1fdp;\" />",
                              w2px, w2dp);

                auto nearestAllies = WorldTracker::Instance().FindNearestAliveTeammates(3);
                auto truncUtf8Cols = [](const std::string& src, int maxCols) -> std::string {
                    std::string out;
                    int cols = 0;
                    size_t i = 0;
                    while (i < src.size()) {
                        unsigned char c = static_cast<unsigned char>(src[i]);
                        size_t len = 1;
                        int w = 1;
                        if ((c & 0xE0) == 0xC0) { len = 2; w = 1; }
                        else if ((c & 0xF0) == 0xE0) { len = 3; w = 2; }
                        else if ((c & 0xF8) == 0xF0) { len = 4; w = 2; }
                        if (i + len > src.size()) break;
                        if (cols + w > maxCols) {
                            out += "..";
                            break;
                        }
                        out.append(src, i, len);
                        cols += w;
                        i += len;
                    }
                    return out;
                };

                rml += "<div class=\"ds-wrap downed\"><div class=\"ds-kicker-bar\">";
                rml += "<div class=\"ds-kicker-grp\"><div class=\"ds-dm\"></div><span class=\"ds-kicker\">ISAC // CRITICAL TRAUMA</span></div>";
                rml += "<span class=\"ds-timer-tag\">" + std::string(tmBuf) + "</span></div>";
                rml += "<div class=\"ds-card downed\">";
                if (IsBlurEnabled()) {
                    rml += "<img class=\"frosted-bg\" src=\"$backdrop_blur\" /><div class=\"ds-scrim\"></div>";
                }
                rml += "<div class=\"ds-edge-left\"></div><div class=\"ds-edge-top\"></div><div class=\"ds-edge-bot\"></div><div class=\"ds-inner\">";
                rml += "<div class=\"ds-main-row\"><div class=\"ds-left-col\">";
                rml += "<div class=\"ds-head-line\"><span class=\"ds-title\">" +
                       EscapeRml(Tr("down.headline", "\xE7\x89\xB9\xE5\xB7\xA5\xE5\xB7\xB2\xE5\x80\x92\xE5\x9C\xB0")) +
                       "</span><span class=\"ds-badge-down\">AGENT DOWN</span></div>";
                rml += "<div class=\"ds-cause-row\"><span class=\"ds-cause-lbl\">" +
                       EscapeRml(Tr("down.killed_by", "\xE5\x87\xBB\xE6\x9D\x80\xE6\x9D\xA5\xE6\xBA\x90")) + "</span><span class=\"ds-cause-chip\">" +
                       EscapeRml(!causeText.empty() ? causeText : TrStr("down.signal_lost", "\xE7\x94\x9F\xE5\x91\xBD\xE4\xBD\x93\xE5\xBE\x81\xE4\xB8\xAD\xE6\x96\xAD")) +
                       "</span></div></div>";
                rml += "<div class=\"ds-ecg-col\"><div class=\"ds-ecg-box\"><div class=\"ds-ecg-track\">";
                rml += ecgImg1;
                rml += ecgImg2;
                rml += "</div><span class=\"ds-ecg-bpm\">0 BPM</span></div>";
                rml += "<div class=\"ds-wait-lbl\">" + EscapeRml(Tr("down.pill", "\xE7\xAD\x89\xE5\xBE\x85\xE5\x8C\xBB\xE7\x96\x97\xE5\x8C\x85\xE6\x95\x91\xE6\x8F\xB4 / \xE5\xA4\x8D\xE6\xB4\xBB")) + "</div></div>";
                rml += "</div><div class=\"ds-divider\"></div><div class=\"ds-foot-row\">";
                if (!nearestAllies.empty()) {
                    const int maxNameCols = (nearestAllies.size() >= 3) ? 10 : ((nearestAllies.size() == 2) ? 14 : 22);
                    rml += "<div class=\"ds-ally-grp\"><div class=\"ds-med-plus\">+</div><div class=\"ds-ally-text\">";
                    rml += "<div class=\"ds-ally-lbl\">" + EscapeRml(Tr("down.nearest_ally", "\xE6\x9C\x80\xE8\xBF\x91\xE5\xAD\x98\xE6\xB4\xBB\xE9\x98\x9F\xE5\x8F\x8B")) + "</div>";
                    rml += "<div class=\"ds-allies-row\">";
                    for (const auto& ally : nearestAllies) {
                        SquadColorRgb sc = WorldTracker::GetSquadColor(ally.playerIndex, GetAllyGlowColorMode());
                        char distBuf[24];
                        std::snprintf(distBuf, sizeof(distBuf), "%dm", static_cast<int>(std::lround(ally.distMeters)));
                        rml += "<div class=\"ds-ally-chip\"><div class=\"ds-ally-dm\" style=\"background-color: ";
                        rml += sc.hex;
                        rml += ";\"></div><span class=\"ds-ally-name\">" +
                               EscapeRml(truncUtf8Cols(ally.name, maxNameCols)) +
                               "</span><span class=\"ds-ally-dist\">" + distBuf + "</span></div>";
                    }
                    rml += "</div></div></div>";
                } else {
                    rml += "<div class=\"ds-ally-grp\"><div class=\"ds-med-plus warn\">!</div><span class=\"ds-sub-warn\">" +
                           EscapeRml(Tr("down.no_ally", "\xE9\x99\x84\xE8\xBF\x91\xE6\x9A\x82\xE6\x97\xA0\xE5\x8F\xAF\xE8\xBE\xBE\xE5\xAD\x98\xE6\xB4\xBB\xE9\x98\x9F\xE5\x8F\x8B")) +
                           "</span></div>";
                }
                rml += "</div></div></div></div>";
            } else {
                localDiedAt_ = -100.0;
            }
        } else if (hs.health > 0) {
            localDiedAt_ = -100.0;
        }
        if (rml != lastDownedSpecRml_) {
            dsEl->SetInnerRML(rml);
            lastDownedSpecRml_ = std::move(rml);
        }
    }

    // 2h. Modern High-Res 3D-Projected Loot Pillar Badges + Close-Range Weapon Silhouette Card!
    {
        const bool showLootUi = IsLootBeamsEnabled() && IsLootBadgeEnabled() && hs.inGame && !hs.hideCombatHud &&
                                !hs.intermission && !ScoreboardTracker::Instance().IsVisible() &&
                                !ConfigMenu::Instance().IsOpen();
        const int vpW = (std::max)(640, hs.screenWidth);
        const int vpH = (std::max)(480, hs.screenHeight);
        const float vpWf = static_cast<float>(vpW);
        const float vpHf = static_cast<float>(vpH);
        const float uiH = context_ ? static_cast<float>((std::max)(480, context_->GetDimensions().y)) : vpHf;

        auto lootKindMeta = [](LootKind k, const char*& cls, const char*& tier, const char*& ico) {
            if (k == LootKind::HeavyWeapon) { cls = "heavy"; tier = "EXOTIC"; ico = "../icons/icon_shd_phoenix.tga"; }
            else if (k == LootKind::Medkit) { cls = "medkit"; tier = "MEDKIT"; ico = "../icons/icon_medkit.tga"; }
            else if (k == LootKind::Armor) { cls = "armor"; tier = "ARMOR"; ico = "../icons/icon_armor.tga"; }
            else if (k == LootKind::Ammo) { cls = "ammo"; tier = "AMMO"; ico = "../icons/icon_ammo.tga"; }
            else { cls = "weapon"; tier = "HIGH-END"; ico = "../icons/icon_weapon.tga"; }
        };

        const TrackedLootItem* inspectItem = nullptr;
        float inspectSx = 0.0f, inspectSy = 0.0f, inspectDistM = 0.0f;

        if (Rml::Element* lbEl = overlayDoc_->GetElementById("loot-badges-slot")) {
            std::string bRml;
            if (showLootUi) {
                const auto& loot = WorldTracker::Instance().GetLootItems();
                const float maxRangeM = (std::min)(GetLootBeamRangeMeters(), 32.0f);

                struct BadgeCand {
                    const TrackedLootItem* item;
                    float distM;
                    float sx, sy;
                    float dot;
                };
                std::vector<BadgeCand> cands;
                cands.reserve(loot.size());

                float bestInspectScore = 1e9f;
                for (const auto& item : loot) {
                    if (!item.isPreview && item.kind == LootKind::Ammo && !IsLootAmmoEnabled()) continue;
                    const float bob = std::sin(static_cast<float>(hs.elapsedTime) * 2.2f + static_cast<float>(item.entIndex) * 1.1f) * 1.6f;
                    const float anchorZ = item.floorZ + ((item.kind == LootKind::Ammo) ? 26.0f : 38.0f) + bob;
                    float dx = item.worldPos[0] - hs.viewOrg[0];
                    float dy = item.worldPos[1] - hs.viewOrg[1];
                    float dz = anchorZ - hs.viewOrg[2];
                    float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
                    float distM = dist / 39.37f;
                    if (distM < 0.55f || distM > maxRangeM) continue;

                    float dot = (dx * hs.viewForward[0] + dy * hs.viewForward[1] + dz * hs.viewForward[2]) / dist;
                    if (dot < 0.35f) continue;

                    float anchor[3] = {item.worldPos[0], item.worldPos[1], anchorZ};
                    float sx = 0.0f, sy = 0.0f, dU = 0.0f;
                    if (!WorldTracker::ProjectWorldToScreen(anchor, vpW, vpH, sx, sy, dU)) continue;
                    if (!item.isPreview && !WorldTracker::HasWorldLineOfSight(hs.viewOrg, anchor)) continue;

                    cands.push_back({&item, distM, sx, sy, dot});

                    if (distM <= 4.6f && dot >= 0.78f) {
                        float score = (1.0f - dot) * 40.0f + distM * 0.45f;
                        if (score < bestInspectScore) {
                            bestInspectScore = score;
                            inspectItem = &item;
                            inspectSx = sx;
                            inspectSy = sy;
                            inspectDistM = distM;
                        }
                    }
                }

                if (cands.size() > 10) {
                    std::nth_element(cands.begin(), cands.begin() + 10, cands.end(),
                                     [](const BadgeCand& a, const BadgeCand& b) { return a.distM < b.distM; });
                    cands.resize(10);
                }

                for (const auto& c : cands) {
                    // When the close inspection card is active for this item, keep badge subtle or fade it cleanly
                    float badgeAlpha = std::clamp((maxRangeM - c.distM) / (std::max)(2.0f, maxRangeM * 0.25f), 0.0f, 1.0f);
                    if (c.item == inspectItem) {
                        badgeAlpha *= std::clamp((c.distM - 2.4f) / 1.8f, 0.25f, 1.0f);
                    }
                    if (badgeAlpha <= 0.04f) continue;

                    const char *cls, *tier, *ico;
                    lootKindMeta(c.item->kind, cls, tier, ico);
                    const float sc = std::clamp(5.2f / (c.distM + 2.8f), 0.56f, 1.12f);
                    const float uiX = (c.sx / vpWf) * uiW - 15.0f * dpR;
                    const float uiY = (c.sy / vpHf) * uiH - 18.0f * dpR;

                    char sty[96];
                    std::snprintf(sty, sizeof(sty), "left: %.0fpx; top: %.0fpx; opacity: %.2f; transform: scale(%.2f);",
                                  uiX, uiY, badgeAlpha * 0.94f, sc);
                    bRml += "<div class=\"loot-badge " + std::string(cls) + "\" style=\"" + std::string(sty) + "\">";
                    bRml += "<div class=\"loot-badge-top\"></div><div class=\"loot-badge-sq\">";
                    bRml += "<img class=\"loot-badge-ico\" src=\"" + std::string(ico) + "\" />";
                    bRml += "</div><div class=\"loot-badge-bot\"></div></div>";
                }
            }
            if (bRml != lastLootBadgesRml_) {
                lbEl->SetInnerRML(bRml);
                lastLootBadgesRml_ = std::move(bRml);
            }
        }

        if (Rml::Element* ltEl = overlayDoc_->GetElementById("loot-tag-slot")) {
            std::string rml;
            if (showLootUi && inspectItem) {
                const char *cls, *tier, *ico;
                lootKindMeta(inspectItem->kind, cls, tier, ico);

                const float uiX = (inspectSx / vpWf) * uiW + 22.0f * dpR;
                const float uiY = (inspectSy / vpHf) * uiH - 18.0f * dpR;
                const float alpha = std::clamp((4.6f - inspectDistM) / 1.0f, 0.0f, 1.0f);
                char posSty[96], distBuf[16];
                std::snprintf(posSty, sizeof(posSty), "left: %.0fpx; top: %.0fpx; opacity: %.2f;", uiX, uiY, alpha);
                std::snprintf(distBuf, sizeof(distBuf), "%.1fm", inspectDistM);

                // Resolve authentic native & third-party weapon silhouette via WeaponIconCache ($wpn_icon:) for ground weapons!
                std::string iconHtml;
                if ((!inspectItem->weaponSpriteName.empty() || !inspectItem->modelPath.empty()) &&
                    renderInterface_ && renderInterface_->IsReady()) {
                    const CachedWeaponIcon* wIcon = nullptr;
                    std::string finalSpr;

                    // Stage 1: Exact / fuzzy lookup in server-registered WeaponList / CustWeapon records
                    std::string resolvedSpr = WeaponSelector::Instance().ResolveSpritePathByName(
                        inspectItem->weaponSpriteName, inspectItem->modelPath);
                    if (resolvedSpr.empty()) resolvedSpr = inspectItem->weaponSpriteName;
                    if (!resolvedSpr.empty()) {
                        wIcon = WeaponIconCache::Instance().GetOrLoad(renderInterface_->GetGl(), resolvedSpr);
                        if (wIcon && wIcon->texId) finalSpr = resolvedSpr;
                    }

                    // Stage 2: Unowned custom/Exotic weapon fallback via one-time local sprites/**/*.txt index
                    if ((!wIcon || !wIcon->texId) && !inspectItem->modelPath.empty()) {
                        std::string modelSpr = WeaponIconCache::Instance().ResolveByModelPath(
                            inspectItem->modelPath, inspectItem->weaponSpriteName);
                        if (!modelSpr.empty() && modelSpr != resolvedSpr) {
                            wIcon = WeaponIconCache::Instance().GetOrLoad(renderInterface_->GetGl(), modelSpr);
                            if (wIcon && wIcon->texId) finalSpr = modelSpr;
                        }
                    }

                    if (wIcon && wIcon->texId && wIcon->width > 0 && wIcon->height > 0 && !finalSpr.empty()) {
                        const float aspect = static_cast<float>(wIcon->width) / static_cast<float>(wIcon->height);
                        float ih = 22.0f;
                        float iw = ih * aspect;
                        if (iw > 66.0f) { iw = 66.0f; ih = iw / (std::max)(0.25f, aspect); }
                        if (ih > 24.0f) { ih = 24.0f; iw = ih * aspect; }
                        char silSty[48];
                        std::snprintf(silSty, sizeof(silSty), "width: %.1fdp; height: %.1fdp;", iw, ih);
                        iconHtml = "<img class=\"loot-wpn-sil\" src=\"$wpn_icon:" + EscapeRml(finalSpr) +
                                   "\" style=\"" + std::string(silSty) + "\" />";
                    }
                }
                if (iconHtml.empty()) {
                    iconHtml = "<img class=\"loot-cat-ico\" src=\"" + std::string(ico) + "\" />";
                }

                rml += "<div class=\"loot-card " + std::string(cls) + "\" style=\"" + std::string(posSty) + "\">";
                rml += "<div class=\"loot-icon-wrap\">" + iconHtml + "</div>";
                rml += "<div class=\"loot-meta-col\"><div class=\"loot-meta-top\">";
                rml += "<span class=\"loot-tier-pill\">" + std::string(tier) + "</span>";
                rml += "<span class=\"loot-dist\">" + std::string(distBuf) + "</span></div>";
                rml += "<div class=\"loot-name\">" + EscapeRml(inspectItem->displayName) + "</div></div></div>";
            }
            if (rml != lastLootTagRml_) {
                ltEl->SetInnerRML(rml);
                lastLootTagRml_ = std::move(rml);
            }
        }
    }

    // 3. Mid-Left Auxiliary HudBus Telemetry (cascades neatly right of CTextMenu when open)
    if (Rml::Element* auxEl = overlayDoc_->GetElementById("aux-slot")) {
        float baseAuxPct = 28.0f * dpR * 100.0f / uiW;
        float auxLeftPct = baseAuxPct + (std::max)(0.0f, menuRightPct - baseAuxPct) * menuEase;
        char axBuf[24];
        std::snprintf(axBuf, sizeof(axBuf), "%.2f%%", auxLeftPct);
        SetPropCached(auxEl, "aux.l", "left", axBuf);
        SetPropCached(auxEl, "aux.s", "transform", ovScaleStr);
        std::string rml;
        if (IsBridgeEnabled()) {
            auto panels = br.GetAuxPanels();
            for (const auto* p : panels) {
                if (!p || p->lines.empty()) continue;
                char styBuf[80];
                std::snprintf(styBuf, sizeof(styBuf), "opacity: %.2f; transform: translateX(%.1fdp);", p->alpha, -p->slidePx);
                rml += "<div class=\"tel-card glass-tile\" style=\"";
                rml += styBuf;
                rml += "\"><img class=\"frosted-bg\" src=\"$backdrop_blur\" /><div class=\"tel-inner\">";
                rml += "<div class=\"tel-kicker\">" + EscapeRml(FormatAuxKicker(p->slotId)) + "</div>";
                size_t maxL = (std::min)(p->lines.size(), static_cast<size_t>(16));
                for (size_t i = 0; i < maxL; ++i) {
                    rml += (i == 0) ? "<div class=\"tel-line title\">" : "<div class=\"tel-line\">";
                    rml += EscapeRml(p->lines[i]) + "</div>";
                }
                rml += "</div></div>";
            }
        }
        if (rml != lastAuxRml_) {
            auxEl->SetInnerRML(rml);
            lastAuxRml_ = std::move(rml);
        }
    }

    // 3b. Open Bridge v2 Declarative Server-Defined Building-Block Widgets
    bool bridgeWpnWidgetActive = false;
    const BridgeWidget* bridgeWpnWidget = nullptr;
    if (Rml::Element* wgtEl = overlayDoc_->GetElementById("widgets-slot")) {
        std::string rml;
        if (IsBridgeEnabled()) {
            const bool dragPreview = ConfigMenu::Instance().IsDragMode();
            const float effOvScale = GetEffectiveOverlayScale();
            auto splitStrLocal = [](const std::string& s, char d) {
                std::vector<std::string> out;
                size_t pos = 0;
                while (pos <= s.size()) {
                    size_t f = s.find(d, pos);
                    if (f == std::string::npos) { out.push_back(s.substr(pos)); break; }
                    out.push_back(s.substr(pos, f - pos));
                    pos = f + 1;
                }
                return out;
            };
            for (const auto& bw : br.GetWidgets()) {
                if (!br.IsWidgetEnabled(bw.id)) continue;
                if (br.IsConnected() && bw.hasWpnIcon && !bridgeWpnWidget) {
                    bridgeWpnWidget = &bw;
                }
                if (!bw.active && !dragPreview) continue;
                const float alpha = bw.active ? bw.alpha : 0.88f;
                if (alpha <= 0.01f) continue;
                if (bw.active && bw.hasWpnIcon) bridgeWpnWidgetActive = true;

                const float wx = br.GetWidgetX(bw.id);
                const float wy = br.GetWidgetY(bw.id);
                const float wsc = br.GetWidgetScale(bw.id) * effOvScale;
                const bool isBanner = (bw.style == "banner");
                const bool isFrameless = (bw.style == "frameless" || bw.style == "frameless_c");
                const bool isCentered = (isBanner || bw.style == "frameless_c");
                const bool alignRight = (!isCentered && wx >= 50.0f);

                char ancSty[192];
                if (isCentered) {
                    std::snprintf(ancSty, sizeof(ancSty),
                                  "left: %.2f%%; top: %.2f%%; width: %.0fdp; transform: translateX(-50%%) translateY(%.1fdp) scale(%.2f); transform-origin: center top; opacity: %.2f;",
                                  wx, wy, bw.widthDp, bw.active ? -bw.slidePx * 0.45f : 0.0f, wsc, alpha);
                } else if (alignRight) {
                    std::snprintf(ancSty, sizeof(ancSty),
                                  "right: %.2f%%; top: %.2f%%; width: %.0fdp; transform: translateX(%.1fdp) scale(%.2f); transform-origin: right top; opacity: %.2f;",
                                  (std::max)(0.0f, 100.0f - wx), wy, bw.widthDp, bw.active ? bw.slidePx : 0.0f, wsc, alpha);
                } else {
                    std::snprintf(ancSty, sizeof(ancSty),
                                  "left: %.2f%%; top: %.2f%%; width: %.0fdp; transform: translateX(%.1fdp) scale(%.2f); transform-origin: left top; opacity: %.2f;",
                                  wx, wy, bw.widthDp, bw.active ? -bw.slidePx : 0.0f, wsc, alpha);
                }

                auto lookupVal = [&](const std::string& k, const std::string& fallback) -> std::string {
                    if (!k.empty()) {
                        auto it = bw.values.find(k);
                        if (it != bw.values.end()) return it->second;
                    }
                    return fallback;
                };
                auto lookupOpt = [&](const std::string& optK, bool fallbackDef) -> bool {
                    if (optK.empty()) return fallbackDef;
                    bool defV = fallbackDef;
                    for (const auto& o : bw.options) {
                        if (o.key == optK) { defV = o.defaultVal; break; }
                    }
                    return br.GetWidgetOpt(bw.id, optK, defV);
                };

                const std::string cardStyleCls = isFrameless ? "frameless" : bw.style;
                std::string extraCardCls;
                if (!isFrameless && alignRight) extraCardCls += " align-right";
                if (!isFrameless && !IsBlurEnabled()) extraCardCls += " no-blur";
                rml += "<div class=\"wgt-anchor\" style=\"";
                rml += ancSty;
                rml += "\"><div class=\"wgt-card style-" + cardStyleCls + extraCardCls + "\"";
                if (!isFrameless) {
                    rml += alignRight ? (" style=\"border-right-color: " + bw.accentHex + ";\"")
                                      : (" style=\"border-left-color: " + bw.accentHex + ";\"");
                }
                rml += ">";
                if (!isFrameless && bw.style != "minimal" && IsBlurEnabled()) {
                    rml += "<img class=\"frosted-bg\" src=\"$backdrop_blur\" />";
                }
                if (isBanner && bw.active) {
                    double bAge = hs.elapsedTime - bw.bornAt;
                    if (bAge >= 0.04 && bAge <= 0.52) {
                        float bt = static_cast<float>((bAge - 0.04) / 0.48);
                        float bx = -90.0f + (1.0f - (1.0f - bt) * (1.0f - bt)) * (bw.widthDp + 180.0f);
                        float bop = std::sin(bt * 3.14159f) * 0.88f;
                        char bsBuf[96];
                        std::snprintf(bsBuf, sizeof(bsBuf), "opacity: %.2f; transform: translateX(%.1fdp);", bop, bx);
                        rml += "<div class=\"shd-sweep-beam gold\" style=\"";
                        rml += bsBuf;
                        rml += "\"></div>";
                    }
                }
                rml += "<div class=\"wgt-inner\">";

                // Sandboxed HTML/RML+CSS Template Renderer (WTPL / WTPL+) with {{key}} data binding & opt/if control
                if (!bw.templateRml.empty()) {
                    auto trimView = [](std::string s) -> std::string {
                        size_t a = 0;
                        while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
                        size_t b = s.size();
                        while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
                        return s.substr(a, b - a);
                    };
                    auto toLowerAscii = [](std::string s) -> std::string {
                        for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                        return s;
                    };
                    auto resolveExpr = [&](const std::string& rawExpr) -> std::string {
                        std::string expr = trimView(rawExpr);
                        if (expr.empty()) return {};
                        if (expr == "_accent") return bw.accentHex;
                        if (expr.size() >= 2 && expr.back() == '%') {
                            std::string k = expr.substr(0, expr.size() - 1);
                            std::string v = lookupVal(k, "");
                            float pct = 0.0f;
                            size_t sl = v.find('/');
                            if (sl != std::string::npos) {
                                float cur = static_cast<float>(std::atof(v.substr(0, sl).c_str()));
                                float mx = (std::max)(0.001f, static_cast<float>(std::atof(v.substr(sl + 1).c_str())));
                                pct = std::clamp(cur * 100.0f / mx, 0.0f, 100.0f);
                            } else if (!v.empty()) {
                                pct = std::clamp(static_cast<float>(std::atof(v.c_str())), 0.0f, 100.0f);
                            }
                            char pb[20];
                            std::snprintf(pb, sizeof(pb), "%.1f%%", pct);
                            return pb;
                        }
                        size_t colon = expr.find(':');
                        if (colon != std::string::npos && colon > 0 && colon + 1 < expr.size()) {
                            std::string k = expr.substr(0, colon);
                            std::string fn = toLowerAscii(expr.substr(colon + 1));
                            std::string v = lookupVal(k, "");
                            if (fn == "cur" || fn == "max" || fn == "pct") {
                                size_t sl = v.find('/');
                                float cur = (sl != std::string::npos) ? static_cast<float>(std::atof(v.substr(0, sl).c_str()))
                                                                      : static_cast<float>(std::atof(v.c_str()));
                                float mx = (sl != std::string::npos) ? (std::max)(0.001f, static_cast<float>(std::atof(v.substr(sl + 1).c_str()))) : 100.0f;
                                if (fn == "cur") return (sl != std::string::npos) ? v.substr(0, sl) : v;
                                if (fn == "max") return (sl != std::string::npos) ? v.substr(sl + 1) : "100";
                                char pb[20];
                                std::snprintf(pb, sizeof(pb), "%.1f%%", std::clamp(cur * 100.0f / mx, 0.0f, 100.0f));
                                return pb;
                            }
                            if (fn == "sec" || fn == "t%") {
                                size_t sl = v.find('/');
                                float rem0 = (sl != std::string::npos) ? static_cast<float>(std::atof(v.substr(0, sl).c_str()))
                                                                       : static_cast<float>(std::atof(v.c_str()));
                                float mx = (sl != std::string::npos) ? (std::max)(0.05f, static_cast<float>(std::atof(v.substr(sl + 1).c_str())))
                                                                     : (std::max)(0.05f, rem0);
                                double updatedAt = hs.elapsedTime;
                                auto uit = bw.valueUpdatedAt.find(k);
                                if (uit != bw.valueUpdatedAt.end()) updatedAt = uit->second;
                                float elapsed = static_cast<float>((std::max)(0.0, hs.elapsedTime - updatedAt));
                                float rem = (std::max)(0.0f, rem0 - elapsed);
                                if (fn == "t%") {
                                    char pb[20];
                                    std::snprintf(pb, sizeof(pb), "%.1f%%", std::clamp(rem * 100.0f / mx, 0.0f, 100.0f));
                                    return pb;
                                }
                                if (rem <= 0.05f) return TrStr("wgt.ready", "\xE5\xB0\xB1\xE7\xBB\xAA");
                                char tb[20];
                                std::snprintf(tb, sizeof(tb), "%.1fs", rem);
                                return tb;
                            }
                            if (fn == "wpn") {
                                return v.empty() ? std::string() : ("$wpn_icon:" + v);
                            }
                        }
                        return lookupVal(expr, "");
                    };
                    auto expandVars = [&](const std::string& in) -> std::string {
                        std::string out;
                        out.reserve(in.size() + 16);
                        size_t pos = 0;
                        while (pos < in.size()) {
                            size_t op = in.find("{{", pos);
                            if (op == std::string::npos) { out.append(in, pos, std::string::npos); break; }
                            out.append(in, pos, op - pos);
                            size_t cl = in.find("}}", op + 2);
                            if (cl == std::string::npos) { out.append(in, op, std::string::npos); break; }
                            out += resolveExpr(in.substr(op + 2, cl - op - 2));
                            pos = cl + 2;
                        }
                        return out;
                    };
                    auto sanitizeCssStyle = [&](const std::string& rawCss) -> std::string {
                        static const std::unordered_set<std::string> kAllowedProps = {
                            "display", "flex", "flex-direction", "flex-wrap", "flex-grow", "flex-shrink",
                            "align-items", "align-self", "justify-content", "box-sizing", "overflow", "vertical-align",
                            "width", "height", "min-width", "max-width", "min-height", "max-height",
                            "margin", "margin-top", "margin-right", "margin-bottom", "margin-left",
                            "padding", "padding-top", "padding-right", "padding-bottom", "padding-left",
                            "border", "border-top", "border-right", "border-bottom", "border-left",
                            "border-color", "border-top-color", "border-right-color", "border-bottom-color", "border-left-color",
                            "border-width", "border-radius", "background-color", "color", "opacity",
                            "font-size", "font-weight", "letter-spacing", "line-height", "text-align", "white-space",
                            "font-family", "font-effect", "image-color",
                            "position", "left", "top", "right", "bottom", "transform"
                        };
                        std::string out;
                        for (const auto& decl : splitStrLocal(rawCss, ';')) {
                            size_t col = decl.find(':');
                            if (col == std::string::npos) continue;
                            std::string prop = toLowerAscii(trimView(decl.substr(0, col)));
                            std::string val = trimView(expandVars(decl.substr(col + 1)));
                            if (prop.empty() || val.empty() || !kAllowedProps.count(prop)) continue;
                            std::string lowVal = toLowerAscii(val);
                            // Hard security checks: reject quotes, angle brackets, semicolons, url(), fixed positioning, wild transforms
                            if (val.find_first_of("\"'<>\\;") != std::string::npos) continue;
                            if (lowVal.find("url(") != std::string::npos || lowVal.find("expression") != std::string::npos) continue;
                            if (prop == "position" && lowVal != "relative" && lowVal != "absolute") continue;
                            if (prop == "transform" && lowVal.rfind("rotate(", 0) != 0 && lowVal != "none") continue;
                            if (prop == "font-family" && lowVal.find("rajdhani") == std::string::npos && lowVal.find("yahei") == std::string::npos) continue;
                            if (prop == "font-effect" && lowVal.rfind("shadow(", 0) != 0 && lowVal != "none") continue;
                            if (!out.empty()) out += ' ';
                            out += prop;
                            out += ": ";
                            out += val;
                            out += ';';
                        }
                        return out;
                    };
                    auto sanitizeImgSrc = [&](const std::string& rawSrc) -> std::string {
                        std::string s = trimView(expandVars(rawSrc));
                        if (s.empty() || s.size() > 80) return {};
                        if (s.find("..") != std::string::npos && s.rfind("../icons/", 0) != 0) return {};
                        if (s.find('\\') != std::string::npos || s.find('"') != std::string::npos || s.find('<') != std::string::npos) return {};
                        if (s == "$backdrop_blur") return s;
                        if (s.rfind("$wpn_icon:", 0) == 0) {
                            std::string sprKey = s.substr(10);
                            if (sprKey.empty() || sprKey.find(':') != std::string::npos || sprKey.find("..") != std::string::npos) return {};
                            if (renderInterface_ && renderInterface_->IsReady()) {
                                WeaponIconCache::Instance().GetOrLoad(renderInterface_->GetGl(), sprKey);
                            }
                            return s;
                        }
                        if (s.rfind("../icons/", 0) == 0 && s.size() > 13 && s.substr(s.size() - 4) == ".tga") {
                            std::string fname = s.substr(9);
                            if (fname.find('/') != std::string::npos || fname.find("..") != std::string::npos) return {};
                            return s;
                        }
                        return {};
                    };

                    const std::string& tpl = bw.templateRml;
                    std::vector<std::string> openTags;
                    int skipDepth = 0;
                    int emittedElems = 0;
                    std::string tplOut;
                    tplOut.reserve(tpl.size() + 256);

                    size_t pos = 0;
                    while (pos < tpl.size() && tplOut.size() < 12288) {
                        size_t lt = tpl.find('<', pos);
                        if (lt == std::string::npos) {
                            if (skipDepth == 0) {
                                std::string txt = expandVars(tpl.substr(pos));
                                auto lines = splitStrLocal(txt, '~');
                                for (size_t li = 0; li < lines.size(); ++li) {
                                    if (li > 0) tplOut += "<br />";
                                    tplOut += EscapeRml(lines[li]);
                                }
                            }
                            break;
                        }
                        if (lt > pos && skipDepth == 0) {
                            std::string txt = expandVars(tpl.substr(pos, lt - pos));
                            auto lines = splitStrLocal(txt, '~');
                            for (size_t li = 0; li < lines.size(); ++li) {
                                if (li > 0) tplOut += "<br />";
                                tplOut += EscapeRml(lines[li]);
                            }
                        }
                        size_t gt = tpl.find('>', lt + 1);
                        if (gt == std::string::npos) break;
                        std::string rawTag = trimView(tpl.substr(lt + 1, gt - lt - 1));
                        pos = gt + 1;
                        if (rawTag.empty() || rawTag[0] == '!') continue;

                        if (rawTag[0] == '/') {
                            std::string closeName = toLowerAscii(trimView(rawTag.substr(1)));
                            if (skipDepth > 0) {
                                --skipDepth;
                            } else if (!openTags.empty() && openTags.back() == closeName) {
                                tplOut += "</" + closeName + ">";
                                openTags.pop_back();
                            }
                            continue;
                        }

                        bool selfClose = (!rawTag.empty() && rawTag.back() == '/');
                        if (selfClose) rawTag = trimView(rawTag.substr(0, rawTag.size() - 1));

                        size_t sp = 0;
                        while (sp < rawTag.size() && !std::isspace(static_cast<unsigned char>(rawTag[sp]))) ++sp;
                        std::string tagName = toLowerAscii(rawTag.substr(0, sp));
                        const bool isVoid = (tagName == "img" || tagName == "br");
                        const bool allowedTag = (tagName == "div" || tagName == "span" || tagName == "img" || tagName == "br");

                        if (skipDepth > 0) {
                            if (!selfClose && !isVoid) ++skipDepth;
                            continue;
                        }
                        if (!allowedTag || emittedElems >= 96 || openTags.size() >= 12) {
                            if (!selfClose && !isVoid) ++skipDepth;
                            continue;
                        }

                        // Parse safe attributes (class, style, src, opt, if)
                        std::string attrClass, attrStyle, attrSrc, attrOpt, attrIf;
                        size_t ap = sp;
                        while (ap < rawTag.size()) {
                            while (ap < rawTag.size() && std::isspace(static_cast<unsigned char>(rawTag[ap]))) ++ap;
                            if (ap >= rawTag.size()) break;
                            size_t kStart = ap;
                            while (ap < rawTag.size() && rawTag[ap] != '=' && !std::isspace(static_cast<unsigned char>(rawTag[ap]))) ++ap;
                            std::string ak = toLowerAscii(rawTag.substr(kStart, ap - kStart));
                            while (ap < rawTag.size() && std::isspace(static_cast<unsigned char>(rawTag[ap]))) ++ap;
                            std::string av;
                            if (ap < rawTag.size() && rawTag[ap] == '=') {
                                ++ap;
                                while (ap < rawTag.size() && std::isspace(static_cast<unsigned char>(rawTag[ap]))) ++ap;
                                if (ap < rawTag.size() && (rawTag[ap] == '"' || rawTag[ap] == '\'')) {
                                    char q = rawTag[ap++];
                                    size_t vStart = ap;
                                    while (ap < rawTag.size() && rawTag[ap] != q) ++ap;
                                    av = rawTag.substr(vStart, ap - vStart);
                                    if (ap < rawTag.size()) ++ap;
                                } else {
                                    size_t vStart = ap;
                                    while (ap < rawTag.size() && !std::isspace(static_cast<unsigned char>(rawTag[ap]))) ++ap;
                                    av = rawTag.substr(vStart, ap - vStart);
                                }
                            }
                            if (ak == "class") attrClass = av;
                            else if (ak == "style") attrStyle = av;
                            else if (ak == "src") attrSrc = av;
                            else if (ak == "opt" || ak == "data-opt") attrOpt = av;
                            else if (ak == "if" || ak == "data-if") attrIf = av;
                        }

                        // Evaluate zero-latency opt= and if= visibility guards
                        bool condOk = true;
                        if (!attrOpt.empty() && !lookupOpt(trimView(attrOpt), true)) condOk = false;
                        if (condOk && !attrIf.empty()) {
                            std::string ik = trimView(attrIf);
                            bool invert = (!ik.empty() && ik[0] == '!');
                            if (invert) ik = trimView(ik.substr(1));
                            std::string iv = trimView(lookupVal(ik, ""));
                            bool truthy = (!iv.empty() && iv != "0" && toLowerAscii(iv) != "false");
                            if (invert ? truthy : !truthy) condOk = false;
                        }
                        if (!condOk) {
                            if (!selfClose && !isVoid) ++skipDepth;
                            continue;
                        }

                        if (tagName == "img") {
                            std::string safeSrc = sanitizeImgSrc(attrSrc);
                            if (safeSrc.empty()) continue;
                            std::string safeCls;
                            for (char ch : expandVars(attrClass)) {
                                if (std::isalnum(static_cast<unsigned char>(ch)) || ch == '_' || ch == '-' || ch == ' ') safeCls.push_back(ch);
                            }
                            std::string safeSty = sanitizeCssStyle(attrStyle);
                            tplOut += "<img";
                            if (!safeCls.empty()) tplOut += " class=\"" + safeCls + "\"";
                            tplOut += " src=\"" + safeSrc + "\"";
                            if (!safeSty.empty()) tplOut += " style=\"" + safeSty + "\"";
                            tplOut += " />";
                            ++emittedElems;
                            continue;
                        }
                        if (tagName == "br") {
                            tplOut += "<br />";
                            ++emittedElems;
                            continue;
                        }

                        std::string safeCls;
                        for (char ch : expandVars(attrClass)) {
                            if (std::isalnum(static_cast<unsigned char>(ch)) || ch == '_' || ch == '-' || ch == ' ') safeCls.push_back(ch);
                        }
                        std::string safeSty = sanitizeCssStyle(attrStyle);
                        tplOut += "<" + tagName;
                        if (!safeCls.empty()) tplOut += " class=\"" + safeCls + "\"";
                        if (!safeSty.empty()) tplOut += " style=\"" + safeSty + "\"";
                        if (selfClose) {
                            tplOut += " />";
                        } else {
                            tplOut += ">";
                            openTags.push_back(tagName);
                        }
                        ++emittedElems;
                    }
                    // Auto-balance any unclosed tags so malformed templates can NEVER break RmlUi XML parsing!
                    while (!openTags.empty()) {
                        tplOut += "</" + openTags.back() + ">";
                        openTags.pop_back();
                    }
                    rml += tplOut;
                } else for (const auto& blk : bw.blocks) {
                    if (!blk.optKey.empty() && !lookupOpt(blk.optKey, true)) continue;

                    const std::string& col = blk.colorHex.empty() ? bw.accentHex : blk.colorHex;
                    if (blk.type == WidgetBlockType::Header) {
                        std::string titleTxt = lookupVal(blk.key, blk.label);
                        std::string badgeTxt = !blk.styleArg.empty() ? lookupVal(blk.styleArg, "") : "";
                        rml += "<div class=\"wgt-hdr\"><div class=\"wgt-hdr-left\">"
                               "<span class=\"wgt-hdr-dm\" style=\"background-color: " + col + ";\"></span>"
                               "<span class=\"wgt-hdr-title\">" + EscapeRml(titleTxt) + "</span></div>";
                        if (!badgeTxt.empty()) {
                            rml += "<span class=\"wgt-hdr-badge\" style=\"border-color: " + col + ";\">" + EscapeRml(badgeTxt) + "</span>";
                        }
                        rml += "</div>";
                    } else if (blk.type == WidgetBlockType::Text) {
                        std::string txt = lookupVal(blk.key, blk.label);
                        if (txt.empty()) continue;
                        if (blk.styleArg == "sub") {
                            auto items = splitStrLocal(txt, ';');
                            rml += "<div class=\"gear-sub-row\">";
                            bool firstSub = true;
                            for (const auto& it : items) {
                                if (it.empty()) continue;
                                if (!firstSub) rml += "<span class=\"gear-sub-sep\">|</span>";
                                rml += "<span class=\"gear-sub-item\">" + EscapeRml(it) + "</span>";
                                firstSub = false;
                            }
                            rml += "</div>";
                        } else if (blk.styleArg == "summary") {
                            // 1:1 Division 2 Streak Settled Summary Card ("kicker;big;sub;ttlSec")
                            if (blk.timerRemain <= 0.0f && !dragPreview) continue;
                            auto parts = splitStrLocal(txt, ';');
                            std::string kicker = (parts.size() >= 1) ? parts[0] : "";
                            std::string bigTxt = (parts.size() >= 2) ? parts[1] : "";
                            std::string subTxt = (parts.size() >= 3) ? parts[2] : "";
                            float sAlpha = 1.0f;
                            float sSlide = 0.0f;
                            if (!dragPreview && blk.timerMax > 0.1f) {
                                float elapsed = blk.timerMax - blk.timerRemain;
                                float inE = std::clamp(elapsed / 0.20f, 0.0f, 1.0f);
                                float invIn = 1.0f - inE;
                                float easeIn = 1.0f - invIn * invIn * invIn;
                                float outE = std::clamp(blk.timerRemain / 0.40f, 0.0f, 1.0f);
                                sAlpha = easeIn * outE;
                                sSlide = (1.0f - easeIn) * 24.0f + (1.0f - outE) * 14.0f;
                            }
                            char sumSty[80];
                            std::snprintf(sumSty, sizeof(sumSty), "opacity: %.2f; transform: translateX(%.1fdp);", sAlpha, sSlide);
                            rml += "<div class=\"summary-card glass-tile\" style=\"" + std::string(sumSty) + "\">";
                            if (IsBlurEnabled()) rml += "<img class=\"frosted-bg\" src=\"$backdrop_blur\" />";
                            rml += "<div class=\"summary-inner\">";
                            if (!kicker.empty()) rml += "<div class=\"summary-kicker\">" + EscapeRml(kicker) + "</div>";
                            if (!bigTxt.empty()) rml += "<div class=\"summary-big\">" + EscapeRml(bigTxt) + "</div>";
                            if (!subTxt.empty()) rml += "<div class=\"summary-sub\">" + EscapeRml(subTxt) + "</div>";
                            rml += "</div></div>";
                        } else if (blk.styleArg == "banner") {
                            // 1:1 Division 2 Golden SHD Level-Up / Proficiency Banner ("kicker;title;sub")
                            auto parts = splitStrLocal(txt, ';');
                            std::string kicker = (parts.size() >= 1) ? parts[0] : "";
                            std::string title = (parts.size() >= 2) ? parts[1] : "";
                            std::string sub = (parts.size() >= 3) ? parts[2] : "";
                            double bAge = (std::max)(0.0, hs.elapsedTime - bw.bornAt);
                            float inT = std::clamp(static_cast<float>(bAge / 0.22), 0.0f, 1.0f);
                            float inv = 1.0f - inT;
                            float scaleX = 0.80f + 0.20f * (1.0f - inv * inv * inv);
                            float slideY = -12.0f * (inv * inv);
                            char wrapSty[112];
                            std::snprintf(wrapSty, sizeof(wrapSty),
                                          "transform: translateY(%.1fdp) scaleX(%.3f);",
                                          bw.active ? slideY : 0.0f, bw.active ? scaleX : 1.0f);
                            std::string sweepHtml;
                            if (bw.active && bAge >= 0.05 && bAge <= 0.45) {
                                float st = static_cast<float>((bAge - 0.05) / 0.40);
                                float sinv = 1.0f - st;
                                float sx = -105.0f + (1.0f - sinv * sinv) * 705.0f;
                                float sop = std::sin(st * 3.14159f) * 0.88f;
                                char sBuf[96];
                                std::snprintf(sBuf, sizeof(sBuf), "opacity: %.2f; transform: translateX(%.1fdp);", sop, sx);
                                sweepHtml = "<div class=\"shd-sweep-beam gold\" style=\"" + std::string(sBuf) + "\"></div>";
                            }
                            rml += "<div class=\"isac-wrap\" style=\"" + std::string(wrapSty) + "\">"
                                   "<div class=\"isac-main glass-tile levelup\">";
                            if (IsBlurEnabled()) rml += "<img class=\"frosted-bg\" src=\"$backdrop_blur\" />";
                            rml += sweepHtml + "<div class=\"isac-main-inner\">";
                            if (!kicker.empty()) {
                                rml += "<div class=\"isac-kicker\"><div class=\"isac-diamond\"></div><span>" +
                                       EscapeRml(kicker) + "</span></div>";
                            }
                            rml += "<div class=\"isac-title\">" + EscapeRml(title) + "</div>"
                                   "</div><div class=\"isac-accent-bar\"></div></div>";
                            if (!sub.empty()) {
                                rml += "<div class=\"isac-sub glass-tile\">";
                                if (IsBlurEnabled()) rml += "<img class=\"frosted-bg\" src=\"$backdrop_blur\" />";
                                rml += "<div class=\"isac-sub-inner\">" + EscapeRml(sub) + "</div></div>";
                            }
                            rml += "</div>";
                        } else {
                            std::string szCls = (blk.styleArg == "sm" || blk.styleArg == "lg") ? (" " + blk.styleArg) : "";
                            std::string styAttr = blk.colorHex.empty() ? "" : (" style=\"color: " + blk.colorHex + ";\"");
                            size_t s = 0;
                            while (s <= txt.size()) {
                                size_t tilde = txt.find('~', s);
                                std::string part = (tilde == std::string::npos) ? txt.substr(s) : txt.substr(s, tilde - s);
                                rml += "<div class=\"wgt-text" + szCls + "\"" + styAttr + ">" + EscapeRml(part) + "</div>";
                                if (tilde == std::string::npos) break;
                                s = tilde + 1;
                            }
                        }
                    } else if (blk.type == WidgetBlockType::Kv) {
                        std::string v = lookupVal(blk.key, "--");
                        rml += "<div class=\"wgt-kv\"><span class=\"wgt-kv-k\">" + EscapeRml(blk.label) +
                               "</span><span class=\"wgt-kv-v\" style=\"color: " + col + ";\">" + EscapeRml(v) + "</span></div>";
                    } else if (blk.type == WidgetBlockType::Bar) {
                        std::string rawV = lookupVal(blk.key, "");
                        if (blk.styleArg == "hero") {
                            // 1:1 Division 2 16-segment Golden/Red Hero Boss Bar
                            // Format: "hp/max;affix;name" (empty hides this slot!)
                            if (rawV.empty()) continue;
                            auto parts = splitStrLocal(rawV, ';');
                            std::string nums = parts[0];
                            std::string affix = (parts.size() >= 2) ? parts[1] : "";
                            std::string bName = (parts.size() >= 3 && !parts[2].empty()) ? parts[2] : blk.label;
                            size_t sl = nums.find('/');
                            std::string dispNums = nums;
                            if (sl != std::string::npos) {
                                dispNums = nums.substr(0, sl) + " / " + nums.substr(sl + 1);
                            }
                            char pctBuf[24], trBuf[24];
                            std::snprintf(pctBuf, sizeof(pctBuf), "%.1f%%", blk.smoothPct);
                            std::snprintf(trBuf, sizeof(trBuf), "%.1f%%", (std::max)(blk.smoothPct, blk.trailPct));
                            bool crit = (blk.smoothPct <= 25.0f);

                            rml += "<div class=\"boss-entry\"><div class=\"boss-head\"><div class=\"boss-title-group\">"
                                   "<div class=\"boss-emblem\"></div>";
                            for (const auto& chip : ExtractAffixChips(affix)) {
                                rml += "<span class=\"boss-affix-chip\">" + EscapeRml(chip) + "</span>";
                            }
                            rml += "<span class=\"boss-name\">" + EscapeRml(bName) + "</span></div>"
                                   "<span class=\"boss-nums\">" + EscapeRml(dispNums) + "</span></div>"
                                   "<div class=\"boss-bar-outer\">"
                                   "<div class=\"boss-bar-trail\" style=\"width: " + std::string(trBuf) + ";\"></div>"
                                   "<div class=\"" + std::string(crit ? "boss-bar-fill critical" : "boss-bar-fill") +
                                   "\" style=\"width: " + std::string(pctBuf) + ";\"></div>";
                            double bossAge = hs.elapsedTime - bw.bornAt;
                            if (bw.active && bossAge >= 0.04 && bossAge <= 0.46) {
                                float bt = static_cast<float>((bossAge - 0.04) / 0.42);
                                float bx = -90.0f + (1.0f - (1.0f - bt) * (1.0f - bt)) * (bw.widthDp + 100.0f);
                                float bop = std::sin(bt * 3.14159f) * 0.92f;
                                char bsBuf[96];
                                std::snprintf(bsBuf, sizeof(bsBuf), "opacity: %.2f; transform: translateX(%.1fdp);", bop, bx);
                                rml += "<div class=\"shd-sweep-beam gold\" style=\"";
                                rml += bsBuf;
                                rml += "\"></div>";
                            }
                            rml += "<div class=\"boss-seg-grid\">";
                            for (int s = 0; s < 16; ++s) rml += "<div class=\"boss-seg-tick\"></div>";
                            rml += "</div></div></div>";
                        } else if (blk.styleArg == "hairline") {
                            // 1:1 Division 2 Animated XP Hairline Bar
                            // Format: "cur/max;delta;prestige;level;mult"
                            if (rawV.empty()) continue;
                            auto parts = splitStrLocal(rawV, ';');
                            std::string fracStr = parts[0];
                            std::string prestige = (parts.size() >= 3) ? parts[2] : "";
                            std::string lvlStr = (parts.size() >= 4) ? parts[3] : "";
                            std::string multStr = (parts.size() >= 5) ? parts[4] : "";

                            rml += "<div class=\"xp-top-row\"><div class=\"xp-readout-group\">";
                            if (!fracStr.empty()) {
                                rml += "<span class=\"xp-frac\">" + EscapeRml(fracStr) + "</span>";
                                if (blk.recentDelta > 0 && blk.deltaAlpha > 0.02f) {
                                    char opBuf[24];
                                    std::snprintf(opBuf, sizeof(opBuf), "%.2f", blk.deltaAlpha);
                                    rml += "<span class=\"xp-gain-pop\" style=\"opacity: ";
                                    rml += opBuf;
                                    rml += ";\">[+" + std::to_string(blk.recentDelta) + "]</span>";
                                }
                            }
                            rml += "</div><div class=\"xp-level-group\">";
                            if (!prestige.empty()) rml += "<span class=\"xp-prestige\">" + EscapeRml(prestige) + "</span>";
                            if (!lvlStr.empty()) {
                                if (lvlStr.size() == 1 && std::isdigit(static_cast<unsigned char>(lvlStr[0]))) {
                                    lvlStr = "0" + lvlStr;
                                }
                                rml += "<span class=\"xp-lvl-num\">" + EscapeRml(lvlStr) + "</span>";
                            }
                            rml += "</div></div>";

                            const float innerW = isFrameless ? bw.widthDp : (std::max)(120.0f, bw.widthDp - 28.0f);
                            const float barPx = (std::max)(80.0f, innerW - 4.0f);
                            float fillPx = std::clamp(blk.smoothPct * 0.01f, 0.0f, 1.0f) * barPx;
                            float prevPx = std::clamp(blk.previewPct * 0.01f, 0.0f, 1.0f) * barPx;
                            char fillBuf[24], prevBuf[24], curBuf[24];
                            std::snprintf(fillBuf, sizeof(fillBuf), "%.1fdp", fillPx);
                            std::snprintf(prevBuf, sizeof(prevBuf), "%.1fdp", (std::max)(fillPx, prevPx));
                            std::snprintf(curBuf, sizeof(curBuf), "%.1fdp", fillPx + 1.0f);

                            rml += "<div class=\"xp-hairline-wrap\"><div class=\"xp-hairline-base\"></div>"
                                   "<div class=\"xp-tick-left\"></div><div class=\"xp-tick-right\"></div>";
                            if (prevPx > fillPx + 0.8f) {
                                rml += "<div class=\"xp-fill-preview\" style=\"width: " + std::string(prevBuf) + ";\"></div>";
                            }
                            rml += "<div class=\"xp-fill-main\" style=\"width: " + std::string(fillBuf) + ";\"></div>"
                                   "<div class=\"xp-cursor-head\" style=\"left: " + std::string(curBuf) + ";\"></div></div>";
                            if (!multStr.empty()) {
                                rml += "<div class=\"xp-mult-row\"><span class=\"xp-mult-chip\">" + EscapeRml(multStr) + "</span></div>";
                            }
                        } else {
                            char pctBuf[24], trBuf[24];
                            std::snprintf(pctBuf, sizeof(pctBuf), "%.1f%%", blk.smoothPct);
                            std::snprintf(trBuf, sizeof(trBuf), "%.1f%%", blk.trailPct);
                            std::string trkCls = (blk.styleArg == "thick" || blk.styleArg == "thin") ? (" " + blk.styleArg) : "";
                            std::string dispV = rawV.empty() ? std::string(pctBuf) : rawV;
                            rml += "<div class=\"wgt-bar-blk\"><div class=\"wgt-bar-top\"><span class=\"wgt-bar-lbl\">" +
                                   EscapeRml(blk.label) + "</span><span class=\"wgt-bar-val\">" + EscapeRml(dispV) +
                                   "</span></div><div class=\"wgt-bar-track" + trkCls + "\">"
                                   "<div class=\"wgt-bar-trail\" style=\"width: " + std::string(trBuf) + ";\"></div>"
                                   "<div class=\"wgt-bar-fill\" style=\"width: " + std::string(pctBuf) + "; background-color: " + col + ";\"></div>"
                                   "</div></div>";
                        }
                    } else if (blk.type == WidgetBlockType::Meter) {
                        // 1:1 Division 2 Compact Target / Unit HP Card (HitFeedback & multi-unit monitors)
                        // Format: "flags;affix;name;hp/max;lastDmg;extra" (empty hides slot!)
                        std::string rawV = lookupVal(blk.key, "");
                        if (rawV.empty()) continue;
                        auto parts = splitStrLocal(rawV, ';');
                        int flags = (parts.size() >= 1) ? std::atoi(parts[0].c_str()) : 0;
                        bool isDead = (flags & 1) != 0;
                        bool isAlly = (flags & 2) != 0;
                        bool isBreakable = (flags & 4) != 0;
                        bool isInvincible = (flags & 8) != 0;
                        if (isDead && !lookupOpt(blk.deadOptKey, true)) continue;
                        bool showDmg = lookupOpt(blk.dmgOptKey, true);

                        std::string affix = (parts.size() >= 2) ? parts[1] : "";
                        std::string name = (parts.size() >= 3) ? parts[2] : "";
                        std::string hpPair = (parts.size() >= 4) ? parts[3] : "";
                        int lastDmg = (parts.size() >= 5) ? std::atoi(parts[4].c_str()) : 0;
                        std::string extra = (parts.size() >= 6) ? parts[5] : "";

                        size_t sl = hpPair.find('/');
                        std::string dispHp = (sl != std::string::npos)
                                                 ? (hpPair.substr(0, sl) + " / " + hpPair.substr(sl + 1))
                                                 : hpPair;
                        char pctBuf[24], trBuf[24];
                        std::snprintf(pctBuf, sizeof(pctBuf), "%.1f%%", isDead ? 0.0f : (isInvincible ? 100.0f : blk.smoothPct));
                        std::snprintf(trBuf, sizeof(trBuf), "%.1f%%", isDead ? 0.0f : (isInvincible ? 100.0f : (std::max)(blk.smoothPct, blk.trailPct)));

                        std::string cardCls = "hit-card";
                        if (isDead) cardCls += " dead";
                        else if (isAlly) cardCls += " ally";
                        else if (isBreakable) cardCls += " breakable";

                        std::string nameCls = "hit-name";
                        if (isDead) nameCls += " dead";
                        else if (isAlly) nameCls += " ally";

                        std::string fillCls = "hit-bar-fill";
                        if (isInvincible) fillCls += " invincible";
                        else if (isAlly) fillCls += " ally";
                        else if (isBreakable) fillCls += " breakable";

                        rml += "<div class=\"" + cardCls + "\"><div class=\"hit-head\"><div class=\"hit-title-group\">";
                        if (isDead) {
                            rml += "<span class=\"hit-dead-badge\">" + TrStr("hit.killed", "\xE5\xB7\xB2\xE5\x87\xBB\xE6\x9D\x80") + "</span>";
                        } else {
                            for (const auto& chip : ExtractAffixChips(affix)) {
                                rml += "<span class=\"hit-affix\">" + EscapeRml(chip) + "</span>";
                            }
                        }
                        rml += "<span class=\"" + nameCls + "\">" + EscapeRml(name) + "</span></div><div class=\"hit-right\">";
                        if (isDead) {
                            if (!extra.empty()) rml += "<span class=\"hit-dead-by\">" + EscapeRml(extra) + "</span>";
                        } else {
                            if (showDmg && lastDmg > 0) {
                                rml += "<span class=\"hit-dmg-pop\">-" + std::to_string(lastDmg) + "</span>";
                            }
                            if (!isInvincible) rml += "<span class=\"hit-nums\">" + EscapeRml(dispHp) + "</span>";
                            else rml += "<span class=\"hit-nums\">IMMUNE</span>";
                        }
                        rml += "</div></div>";
                        if (!isDead) {
                            rml += "<div class=\"hit-bar-outer\"><div class=\"hit-bar-trail\" style=\"width: " + std::string(trBuf) +
                                   ";\"></div><div class=\"" + fillCls + "\" style=\"width: " + std::string(pctBuf) + ";\"></div></div>";
                            if (!extra.empty()) rml += "<div class=\"hit-sub\">" + EscapeRml(extra) + "</div>";
                        }
                        rml += "</div>";
                    } else if (blk.type == WidgetBlockType::WpnIcon) {
                        // 1:1 Division 2 Weapon Silhouette + Name/Category + Optional Inline Stat Row
                        // Format: "rawSprName;displayName;category;k1:v1,k2:v2,..."
                        std::string rawV = lookupVal(blk.key, blk.label);
                        if (rawV.empty()) continue;
                        auto parts = splitStrLocal(rawV, ';');
                        std::string rawName = (parts.size() >= 1) ? parts[0] : "";
                        std::string dispName = (parts.size() >= 2 && !parts[1].empty()) ? parts[1] : rawName;
                        std::string catStr = (parts.size() >= 3) ? parts[2] : "";
                        std::string statsCsv = (parts.size() >= 4) ? parts[3] : "";

                        const CachedWeaponIcon* icon = nullptr;
                        std::string resolvedSpr;
                        if (renderInterface_ && renderInterface_->IsReady() && !rawName.empty()) {
                            resolvedSpr = WeaponSelector::Instance().ResolveSpritePathByName(rawName);
                            icon = WeaponIconCache::Instance().GetOrLoad(renderInterface_->GetGl(), resolvedSpr);
                        }
                        rml += "<div class=\"gear-top\">";
                        if (icon && icon->texId && !resolvedSpr.empty()) {
                            float aspect = (icon->height > 0) ? (static_cast<float>(icon->width) / static_cast<float>(icon->height)) : 3.2f;
                            float ih = 34.0f;
                            float iw = ih * aspect;
                            if (iw > 112.0f) { iw = 112.0f; ih = iw / (std::max)(aspect, 0.4f); }
                            char imgSty[64];
                            std::snprintf(imgSty, sizeof(imgSty), "width: %.1fdp; height: %.1fdp;", iw, ih);
                            rml += "<div class=\"gear-icon-box\"><img class=\"gear-icon\" src=\"$wpn_icon:" +
                                   EscapeRml(resolvedSpr) + "\" style=\"" + std::string(imgSty) + "\" /></div>";
                        }
                        rml += "<div class=\"gear-head-meta\"><div class=\"gear-name-row\"><span class=\"gear-name\">" +
                               EscapeRml(dispName) + "</span>";
                        if (!catStr.empty() && catStr != "None" && catStr != "Other") {
                            rml += "<span class=\"gear-cat\" style=\"color: " + bw.accentHex + ";\">" + EscapeRml(catStr) + "</span>";
                        }
                        rml += "</div>";
                        if (!statsCsv.empty()) {
                            rml += "<div class=\"gear-stats-row\">";
                            bool firstStat = true;
                            for (const auto& st : splitStrLocal(statsCsv, ',')) {
                                if (st.empty()) continue;
                                size_t cp = st.find(':');
                                std::string sk = (cp == std::string::npos) ? st : st.substr(0, cp);
                                std::string sv = (cp == std::string::npos) ? "--" : st.substr(cp + 1);
                                rml += "<div class=\"gear-stat\"><span class=\"gs-k\">" + EscapeRml(sk) + "</span>";
                                if (firstStat) {
                                    rml += "<span class=\"gs-v accent\" style=\"color: " + bw.accentHex + ";\">" + EscapeRml(sv) + "</span></div>";
                                } else {
                                    rml += "<span class=\"gs-v\">" + EscapeRml(sv) + "</span></div>";
                                }
                                firstStat = false;
                            }
                            rml += "</div>";
                        }
                        rml += "</div></div>";
                    } else if (blk.type == WidgetBlockType::Grid) {
                        std::string rawV = lookupVal(blk.key, blk.label);
                        if (rawV.empty()) continue;
                        rml += "<div class=\"gear-stats-row\">";
                        bool firstStat = true;
                        for (const auto& st : splitStrLocal(rawV, ';')) {
                            if (st.empty()) continue;
                            size_t cp = st.find(':');
                            std::string sk = (cp == std::string::npos) ? st : st.substr(0, cp);
                            std::string sv = (cp == std::string::npos) ? "--" : st.substr(cp + 1);
                            rml += "<div class=\"gear-stat\"><span class=\"gs-k\">" + EscapeRml(sk) +
                                   "</span><span class=\"" + std::string(firstStat ? "gs-v accent" : "gs-v") +
                                   "\">" + EscapeRml(sv) + "</span></div>";
                            firstStat = false;
                        }
                        rml += "</div>";
                    } else if (blk.type == WidgetBlockType::Hero) {
                        // 1:1 Division 2 Killstreak / Combo Hero Block
                        // Format: "count;tier;tierName;rem/max;pts,mult"
                        std::string rawV = lookupVal(blk.key, "");
                        if (rawV.empty() || blk.heroLastCount <= 0) continue;
                        if (!dragPreview && blk.timerRemain <= 0.0f && blk.timerMax > 0.05f) continue;
                        auto parts = splitStrLocal(rawV, ';');
                        int tier = (parts.size() >= 2) ? std::atoi(parts[1].c_str()) : 1;
                        std::string tierName = (parts.size() >= 3) ? parts[2] : "";
                        std::string subText = (parts.size() >= 5) ? parts[4] : "";
                        std::string tierCls = "tier-" + std::to_string(std::clamp(tier, 1, 4));
                        if (blk.heroFlash > 0.35f) tierCls += " flash";
                        float sc = 1.0f + 0.28f * blk.heroPop;
                        float invE = 1.0f - std::clamp(blk.heroEnter, 0.0f, 1.0f);
                        float easeE = 1.0f - invE * invE * invE;
                        char heroSty[80], scBuf[32];
                        std::snprintf(heroSty, sizeof(heroSty), "opacity: %.2f; transform: translateX(%.1fdp);", easeE, (1.0f - easeE) * 24.0f);
                        std::snprintf(scBuf, sizeof(scBuf), "scale(%.2f)", sc);

                        rml += "<div class=\"streak-hero " + tierCls + "\" style=\"" + std::string(heroSty) + "\">"
                               "<div class=\"streak-banner\"><div class=\"streak-left-col\">"
                               "<span class=\"streak-kicker\">" + EscapeRml(blk.label.empty() ? "STREAK" : blk.label) + "</span>";
                        if (!tierName.empty()) rml += "<span class=\"streak-tier-badge\">" + EscapeRml(tierName) + "</span>";
                        rml += "</div><span class=\"streak-x-num\" style=\"transform: " + std::string(scBuf) +
                               ";\">x" + std::to_string(blk.heroLastCount) + "</span></div>";
                        if (!subText.empty()) {
                            size_t comma = subText.find(',');
                            rml += "<div class=\"streak-stats-line\">";
                            if (comma != std::string::npos) {
                                rml += "<span class=\"streak-pts\">" + EscapeRml(subText.substr(0, comma)) + "</span>"
                                       "<span class=\"streak-mult\">" + EscapeRml(subText.substr(comma + 1)) + "</span>";
                            } else {
                                rml += "<span class=\"streak-pts\">" + EscapeRml(subText) + "</span>";
                            }
                            rml += "</div>";
                        }
                        if (blk.timerRemain > 0.0f && blk.timerMax > 0.05f) {
                            float tPct = std::clamp(blk.timerRemain * 100.0f / blk.timerMax, 0.0f, 100.0f);
                            char tbuf[24];
                            std::snprintf(tbuf, sizeof(tbuf), "%.1f%%", tPct);
                            rml += "<div class=\"streak-timer-track\"><div class=\"streak-timer-fill\" style=\"width: " +
                                   std::string(tbuf) + ";\"></div></div>";
                        }
                        rml += "</div>";
                    } else if (blk.type == WidgetBlockType::Feed) {
                        if (blk.feedItems.empty()) continue;
                        if (blk.styleArg == "action") {
                            rml += "<div class=\"action-feed\">";
                            for (const auto& fe : blk.feedItems) {
                                char styBuf[80];
                                std::snprintf(styBuf, sizeof(styBuf), "opacity: %.2f; transform: translateX(%.1fdp);", fe.alpha, fe.slideX);
                                std::string cls = "action-line";
                                if (fe.kind == "dodge") cls += " dodge";
                                else if (fe.kind == "bonus") cls += " bonus";
                                rml += "<div class=\"" + cls + "\" style=\"" + std::string(styBuf) + "\">" + EscapeRml(fe.left) + "</div>";
                            }
                            rml += "</div>";
                        } else {
                            rml += "<div class=\"kill-feed\">";
                            for (size_t fi = 0; fi < blk.feedItems.size(); ++fi) {
                                const auto& fe = blk.feedItems[fi];
                                bool isLatest = (fi + 1 == blk.feedItems.size());
                                char styBuf[80];
                                std::snprintf(styBuf, sizeof(styBuf), "opacity: %.2f; transform: translateX(%.1fdp);", fe.alpha, fe.slideX);
                                rml += isLatest ? "<div class=\"kill-row latest\" style=\"" : "<div class=\"kill-row\" style=\"";
                                rml += std::string(styBuf) + "\"><div class=\"kill-diamond\"></div>";
                                if (!fe.kind.empty() && fe.kind != "kill") {
                                    rml += "<span class=\"kill-seq\">" + EscapeRml(fe.kind) + "</span>";
                                }
                                rml += "<span class=\"kill-mob\">" + EscapeRml(fe.left) + "</span>";
                                if (!fe.tags.empty()) {
                                    for (const auto& tg : splitStrLocal(fe.tags, ',')) {
                                        if (tg.empty()) continue;
                                        rml += IsHeadshotTag(tg) ? "<span class=\"kill-tag hs\">" : "<span class=\"kill-tag\">";
                                        rml += EscapeRml(tg) + "</span>";
                                    }
                                }
                                if (!fe.right.empty()) rml += "<span class=\"kill-pts\">" + EscapeRml(fe.right) + "</span>";
                                rml += "</div>";
                            }
                            rml += "</div>";
                        }
                    } else if (blk.type == WidgetBlockType::Timer) {
                        float pct = std::clamp(blk.timerRemain * 100.0f / (std::max)(0.1f, blk.timerMax), 0.0f, 100.0f);
                        char pctBuf[24], secBuf[32];
                        std::snprintf(pctBuf, sizeof(pctBuf), "%.1f%%", pct);
                        if (blk.timerRemain <= 0.05f) {
                            std::snprintf(secBuf, sizeof(secBuf), "%s", Tr("wgt.ready", "READY"));
                        } else {
                            std::snprintf(secBuf, sizeof(secBuf), "%.1fs", blk.timerRemain);
                        }
                        rml += "<div class=\"wgt-bar-blk\"><div class=\"wgt-bar-top\"><span class=\"wgt-bar-lbl\">" +
                               EscapeRml(blk.label) + "</span><span class=\"wgt-bar-val\" style=\"color: " + col + ";\">" +
                               EscapeRml(secBuf) + "</span></div><div class=\"wgt-bar-track\">"
                               "<div class=\"wgt-bar-fill\" style=\"width: " + std::string(pctBuf) + "; background-color: " + col + ";\"></div>"
                               "</div></div>";
                    } else if (blk.type == WidgetBlockType::Pills) {
                        std::string rawPills = lookupVal(blk.key, blk.label);
                        if (rawPills.empty()) continue;
                        const bool isChips = (blk.styleArg == "chips");
                        rml += isChips ? "<div class=\"gear-att-row\">" : "<div class=\"wgt-pills\">";
                        size_t pos = 0;
                        int pillCnt = 0;
                        while (pos <= rawPills.size() && pillCnt < 10) {
                            size_t sc = rawPills.find(';', pos);
                            std::string tok = (sc == std::string::npos) ? rawPills.substr(pos) : rawPills.substr(pos, sc - pos);
                            if (!tok.empty()) {
                                std::string label = tok;
                                std::string pCls = "cyan";
                                std::string chipBarHex = bw.accentHex;
                                std::string customSty;
                                size_t colPos = tok.rfind(':');
                                if (colPos != std::string::npos && colPos > 0 && colPos + 1 < tok.size()) {
                                    std::string cTag = tok.substr(colPos + 1);
                                    if (cTag == "orange" || cTag == "cyan" || cTag == "green" ||
                                        cTag == "red" || cTag == "gold" || cTag == "gray") {
                                        label = tok.substr(0, colPos);
                                        pCls = cTag;
                                        if (cTag == "orange") chipBarHex = "#FF921A";
                                        else if (cTag == "cyan") chipBarHex = "#42B2FF";
                                        else if (cTag == "green") chipBarHex = "#44E07E";
                                        else if (cTag == "red") chipBarHex = "#FF4C5C";
                                        else if (cTag == "gold") chipBarHex = "#FFD028";
                                        else if (cTag == "gray") chipBarHex = "#A0B2C6";
                                    } else if (cTag.size() == 7 && cTag[0] == '#') {
                                        label = tok.substr(0, colPos);
                                        chipBarHex = cTag;
                                        customSty = " style=\"border-color: " + cTag + "; color: " + cTag + ";\"";
                                    }
                                }
                                if (isChips) {
                                    rml += "<span class=\"gear-att-chip\" style=\"border-left-color: " + chipBarHex + ";\">" +
                                           EscapeRml(label) + "</span>";
                                } else {
                                    rml += "<span class=\"wgt-pill " + pCls + "\"" + customSty + ">" + EscapeRml(label) + "</span>";
                                }
                                ++pillCnt;
                            }
                            if (sc == std::string::npos) break;
                            pos = sc + 1;
                        }
                        rml += "</div>";
                    } else if (blk.type == WidgetBlockType::Divider) {
                        rml += "<div class=\"wgt-sep\"></div>";
                    } else if (blk.type == WidgetBlockType::Row2) {
                        std::string raw = lookupVal(blk.key, blk.label);
                        if (raw.empty()) continue;
                        rml += "<div class=\"wgt-row2\">";
                        size_t pos = 0;
                        int cells = 0;
                        while (pos <= raw.size() && cells < 2) {
                            size_t sc = raw.find(';', pos);
                            std::string tok = (sc == std::string::npos) ? raw.substr(pos) : raw.substr(pos, sc - pos);
                            if (!tok.empty()) {
                                size_t colPos = tok.find(':');
                                std::string kTxt = (colPos == std::string::npos) ? tok : tok.substr(0, colPos);
                                std::string vTxt = (colPos == std::string::npos) ? "--" : tok.substr(colPos + 1);
                                rml += "<div class=\"wgt-row2-cell\"><div class=\"wgt-row2-k\">" + EscapeRml(kTxt) +
                                       "</div><div class=\"wgt-row2-v\" style=\"color: " + col + ";\">" + EscapeRml(vTxt) + "</div></div>";
                                ++cells;
                            }
                            if (sc == std::string::npos) break;
                            pos = sc + 1;
                        }
                        rml += "</div>";
                    } else if (blk.type == WidgetBlockType::List) {
                        std::string raw = lookupVal(blk.key, blk.label);
                        if (raw.empty()) continue;
                        if (blk.styleArg == "chips") {
                            // 1:1 Division 2 Horizontal Rank Chip Strip (e.g. Boss Top3 DPS)
                            rml += "<div class=\"boss-rank-strip\">";
                            size_t pos = 0;
                            int idx = 0;
                            while (pos <= raw.size() && idx < 6) {
                                size_t sc = raw.find(';', pos);
                                std::string tok = (sc == std::string::npos) ? raw.substr(pos) : raw.substr(pos, sc - pos);
                                if (!tok.empty()) {
                                    size_t colPos = tok.rfind(':');
                                    std::string lTxt = (colPos == std::string::npos) ? tok : tok.substr(0, colPos);
                                    std::string rTxt = (colPos == std::string::npos) ? "" : tok.substr(colPos + 1);
                                    rml += "<div class=\"rank-chip\"><span class=\"rank-idx\">#" + std::to_string(idx + 1) + "</span>"
                                           "<span class=\"rank-name\">" + EscapeRml(lTxt) + "</span>";
                                    if (!rTxt.empty()) rml += "<span class=\"rank-dmg\">" + EscapeRml(rTxt) + "</span>";
                                    rml += "</div>";
                                    ++idx;
                                }
                                if (sc == std::string::npos) break;
                                pos = sc + 1;
                            }
                            rml += "</div>";
                        } else {
                            rml += "<div class=\"wgt-list\">";
                            size_t pos = 0;
                            int rows = 0;
                            while (pos <= raw.size() && rows < 6) {
                                size_t sc = raw.find(';', pos);
                                std::string tok = (sc == std::string::npos) ? raw.substr(pos) : raw.substr(pos, sc - pos);
                                if (!tok.empty()) {
                                    size_t colPos = tok.rfind(':');
                                    std::string lTxt = (colPos == std::string::npos) ? tok : tok.substr(0, colPos);
                                    std::string rTxt = (colPos == std::string::npos) ? "" : tok.substr(colPos + 1);
                                    rml += "<div class=\"wgt-list-row\"><span class=\"wgt-list-l\">" + EscapeRml(lTxt) + "</span>";
                                    if (!rTxt.empty()) {
                                        rml += "<span class=\"wgt-list-r\" style=\"color: " + col + ";\">" + EscapeRml(rTxt) + "</span>";
                                    }
                                    rml += "</div>";
                                    ++rows;
                                }
                                if (sc == std::string::npos) break;
                                pos = sc + 1;
                            }
                            rml += "</div>";
                        }
                    } else if (blk.type == WidgetBlockType::TagRow) {
                        std::string raw = lookupVal(blk.key, blk.label);
                        if (raw.empty()) continue;
                        bool showDesc = lookupOpt(blk.descOptKey, true);
                        // Format: "tagName:color:description" (color in orange/cyan/green/red/gold/gray or #RRGGBB)
                        std::string tagTxt = raw;
                        std::string pCls = "cyan";
                        std::string customSty;
                        std::string descTxt;
                        size_t c1 = raw.find(':');
                        if (c1 != std::string::npos) {
                            tagTxt = raw.substr(0, c1);
                            size_t c2 = raw.find(':', c1 + 1);
                            std::string cTag = (c2 == std::string::npos) ? raw.substr(c1 + 1) : raw.substr(c1 + 1, c2 - c1 - 1);
                            if (c2 != std::string::npos) descTxt = raw.substr(c2 + 1);
                            if (cTag == "orange" || cTag == "cyan" || cTag == "green" ||
                                cTag == "red" || cTag == "gold" || cTag == "gray") {
                                pCls = cTag;
                            } else if (cTag.size() == 7 && cTag[0] == '#') {
                                customSty = " style=\"border-color: " + cTag + "; color: " + cTag + ";\"";
                            }
                        }
                        if (showDesc && !descTxt.empty()) {
                            rml += "<div class=\"wgt-tagrow\"><span class=\"wgt-pill " + pCls + " tagrow-pill\"" + customSty + ">" +
                                   EscapeRml(tagTxt) + "</span><span class=\"wgt-tagrow-desc\">" + EscapeRml(descTxt) + "</span></div>";
                        } else {
                            rml += "<span class=\"wgt-pill " + pCls + "\"" + customSty + ">" + EscapeRml(tagTxt) + "</span>";
                        }
                    }
                }

                rml += "</div></div></div>";
            }
        }
        if (rml != lastWidgetsRml_) {
            wgtEl->SetInnerRML(rml);
            lastWidgetsRml_ = std::move(rml);
        }
    }
    if (bridgeWpnWidgetActive) {
        lastNpWpnSwitchStamp_ = hs.lastWeaponSwitchAt;
    }

    // 4. Mid-Right Division 2 Gear Card (Bridge Weapon Spec or Native Silhouette Card)
    if (Rml::Element* wpnEl = overlayDoc_->GetElementById("weapon-telemetry-slot")) {
        char wpXBuf[24], wyBuf[24];
        if (bridgeWpnWidget) {
            // Plan A: When a bridge server registers a weapon card widget (e.g. np_weapon),
            // vanilla weapon fallbacks automatically follow that bridge widget's anchor & scale!
            const float wx = br.GetWidgetX(bridgeWpnWidget->id);
            const float wy = br.GetWidgetY(bridgeWpnWidget->id);
            const float wsc = br.GetWidgetScale(bridgeWpnWidget->id) * GetEffectiveOverlayScale();
            std::snprintf(wyBuf, sizeof(wyBuf), "%.2f%%", wy);
            if (wx >= 50.0f) {
                std::snprintf(wpXBuf, sizeof(wpXBuf), "%.2f%%", (std::max)(0.0f, 100.0f - wx));
                SetPropCached(wpnEl, "wpn.r", "right", wpXBuf);
                RemovePropCached(wpnEl, "wpn.l", "left");
                SetPropCached(wpnEl, "wpn.to", "transform-origin", "right top");
            } else {
                std::snprintf(wpXBuf, sizeof(wpXBuf), "%.2f%%", wx);
                SetPropCached(wpnEl, "wpn.l", "left", wpXBuf);
                RemovePropCached(wpnEl, "wpn.r", "right");
                SetPropCached(wpnEl, "wpn.to", "transform-origin", "left top");
            }
            SetPropCached(wpnEl, "wpn.t", "top", wyBuf);
            SetPropCached(wpnEl, "wpn.s", "transform", FormatScaleProp(wsc));
        } else {
            std::snprintf(wpXBuf, sizeof(wpXBuf), "%.2f%%", (std::max)(0.0f, 100.0f - GetWpnXPercent()));
            std::snprintf(wyBuf, sizeof(wyBuf), "%.2f%%", GetWpnYPercent());
            SetPropCached(wpnEl, "wpn.r", "right", wpXBuf);
            RemovePropCached(wpnEl, "wpn.l", "left");
            SetPropCached(wpnEl, "wpn.to", "transform-origin", "right top");
            SetPropCached(wpnEl, "wpn.t", "top", wyBuf);
            SetPropCached(wpnEl, "wpn.s", "transform", wpnScaleStr);
        }
        std::string rml;
        if (IsBridgeEnabled()) {
            const auto* wpnHud = br.GetWeaponTelemetryPanel();

            const float chatTuck = 0.0f;
            if (wpnHud && !wpnHud->lines.empty() && (wpnHud->slotId == "WeaponHud" || wpnHud->slotId == "NpwWeaponHud")) {
                float op = wpnHud->alpha * (1.0f - 0.72f * chatTuck);
                float dx = -wpnHud->slidePx - 22.0f * chatTuck;
                char styBuf[80];
                std::snprintf(styBuf, sizeof(styBuf), "opacity: %.2f; transform: translateX(%.1fdp);", op, dx);
                rml += "<div class=\"tel-card wpn glass-tile\" style=\"";
                rml += styBuf;
                rml += "\"><img class=\"frosted-bg\" src=\"$backdrop_blur\" /><div class=\"tel-inner\">";
                rml += "<div class=\"tel-kicker\">SHD // WEAPON SYSTEM</div>";
                size_t maxL = (std::min)(wpnHud->lines.size(), static_cast<size_t>(16));
                for (size_t i = 0; i < maxL; ++i) {
                    rml += (i == 0) ? "<div class=\"tel-line title\">" : "<div class=\"tel-line\">";
                    rml += EscapeRml(wpnHud->lines[i]) + "</div>";
                }
                rml += "</div></div>";
            } else if (wpnHud && !wpnHud->lines.empty()) {
                char opBuf[24];
                std::snprintf(opBuf, sizeof(opBuf), "%.2f", wpnHud->alpha);
                rml += "<div class=\"tel-card wpn glass-tile\" style=\"opacity: ";
                rml += opBuf;
                rml += ";\"><img class=\"frosted-bg\" src=\"$backdrop_blur\" /><div class=\"tel-inner\">";
                rml += "<div class=\"tel-kicker\">SHD // WEAPON SPEC</div>";
                size_t maxL = (std::min)(wpnHud->lines.size(), static_cast<size_t>(16));
                for (size_t i = 0; i < maxL; ++i) {
                    rml += (i == 0) ? "<div class=\"tel-line title\">" : "<div class=\"tel-line\">";
                    rml += EscapeRml(wpnHud->lines[i]) + "</div>";
                }
                rml += "</div></div>";
            }
            if (!rml.empty()) {
                lastNpWpnSwitchStamp_ = hs.lastWeaponSwitchAt;
            }
        }
        // Native Weapon Equipment Card (ANY Sven Co-op server!): shows Weapon Name + Native .spr Silhouette on switch!
        // Suppress if Server Bridge already rendered a spec card for this switch; wait 0.22s grace on bridge servers
        // so server WPN| packets never flash the native card first while vanilla weapons still display cleanly.
        const bool bridgeProtoLive = IsBridgeEnabled() && br.IsConnected();
        const bool npHandledSwitch = (std::fabs(lastNpWpnSwitchStamp_ - hs.lastWeaponSwitchAt) < 0.05);
        const double graceAge = bridgeProtoLive ? 0.22 : 0.0;
        if (rml.empty() && IsWeaponCardEnabled() && hs.hasActiveWeapon && !hs.weaponName.empty() && !npHandledSwitch) {
            const bool dragPrev = ConfigMenu::Instance().IsDragMode() && !bridgeWpnWidget;
            const double age = hs.elapsedTime - hs.lastWeaponSwitchAt;
            constexpr double kNativeCardHold = 3.6;
            if (dragPrev || (age >= graceAge && age <= kNativeCardHold)) {
                const double animAge = (std::max)(0.0, age - graceAge);
                float alpha = 1.0f;
                float slideX = 0.0f;
                float iconSlideX = 0.0f;
                float iconAlpha = 1.0f;
                if (!dragPrev) {
                    float inT = std::clamp(static_cast<float>(animAge / 0.14), 0.0f, 1.0f);
                    float inv = 1.0f - inT;
                    slideX = inv * inv * inv * 24.0f;
                    float rem = static_cast<float>(kNativeCardHold - age);
                    float outT = (rem < 0.42f) ? std::clamp(rem / 0.42f, 0.0f, 1.0f) : 1.0f;
                    float outInv = 1.0f - outT;
                    slideX += outInv * outInv * 12.0f; // Symmetric graceful retreat on fade-out
                    alpha = inT * outT;

                    // Staggered holographic weapon silhouette settle (0.05s delayed after card frame)
                    float icoT = std::clamp(static_cast<float>((animAge - 0.05) / 0.16), 0.0f, 1.0f);
                    float icoInv = 1.0f - icoT;
                    iconSlideX = icoInv * icoInv * icoInv * 14.0f;
                    iconAlpha = icoT;
                }
                std::string sprKey = hs.rawWeaponSpriteName;
                std::string dispName = hs.weaponName;
                if (hs.weaponId > 0) {
                    std::string selLbl, selSpr;
                    if (WeaponSelector::Instance().GetWeaponDisplayAndSprite(hs.weaponId, selLbl, selSpr)) {
                        if (!selLbl.empty()) dispName = selLbl;
                        if (!selSpr.empty()) sprKey = selSpr;
                    }
                }
                const CachedWeaponIcon* icon = nullptr;
                if (renderInterface_ && renderInterface_->IsReady() && !sprKey.empty()) {
                    icon = WeaponIconCache::Instance().GetOrLoad(renderInterface_->GetGl(), sprKey);
                }

                char styBuf[80];
                std::snprintf(styBuf, sizeof(styBuf), "opacity: %.2f; transform: translateX(%.1fdp);", alpha, slideX);
                rml += "<div class=\"native-wpn-card glass-tile\" style=\"";
                rml += styBuf;
                rml += "\"><img class=\"frosted-bg\" src=\"$backdrop_blur\" />";
                if (!dragPrev && animAge >= 0.0 && animAge < 0.32) {
                    const float st = static_cast<float>(animAge / 0.32);
                    const float se = 1.0f - (1.0f - st) * (1.0f - st);
                    const float leftPct = -30.0f + se * 145.0f;
                    const float bOp = (st < 0.25f) ? (st / 0.25f) : (1.0f - (st - 0.25f) / 0.75f);
                    char swSty[64];
                    std::snprintf(swSty, sizeof(swSty), "left: %.1f%%; opacity: %.2f;", leftPct, std::clamp(bOp * 0.88f, 0.0f, 1.0f));
                    rml += "<div class=\"shd-sweep-beam\" style=\"";
                    rml += swSty;
                    rml += "\"></div>";
                }
                rml += "<div class=\"nwc-body\">";
                rml += "<div class=\"nwc-meta\"><div class=\"nwc-kicker\">SHD // EQUIPPED WEAPON</div>";
                rml += "<div class=\"nwc-name\">" + EscapeRml(dispName) + "</div>";
                std::string sub = "SLOT " + std::to_string((std::max)(0, hs.weaponSlot));
                if (hs.clip >= 0) {
                    sub += "  ·  " + std::to_string(hs.clip) + " / " + std::to_string((std::max)(0, hs.reserveAmmo));
                } else if (hs.ammoType >= 0) {
                    sub += "  ·  " + std::to_string((std::max)(0, hs.reserveAmmo));
                } else {
                    sub += "  ·  MELEE";
                }
                rml += "<div class=\"nwc-sub\">" + EscapeRml(sub) + "</div></div>";
                if (icon && icon->texId) {
                    float aspect = (icon->height > 0)
                                       ? (static_cast<float>(icon->width) / static_cast<float>(icon->height))
                                       : 3.0f;
                    float ih = 32.0f;
                    float iw = ih * aspect;
                    if (iw > 102.0f) {
                        iw = 102.0f;
                        ih = iw / (std::max)(aspect, 0.4f);
                    }
                    char imgSty[96];
                    if (iconSlideX > 0.1f || iconAlpha < 0.99f) {
                        std::snprintf(imgSty, sizeof(imgSty), "width: %.1fdp; height: %.1fdp; opacity: %.2f; transform: translateX(%.1fdp);",
                                      iw, ih, iconAlpha, iconSlideX);
                    } else {
                        std::snprintf(imgSty, sizeof(imgSty), "width: %.1fdp; height: %.1fdp;", iw, ih);
                    }
                    rml += "<div class=\"nwc-icon-box\"><img class=\"nwc-icon\" src=\"$wpn_icon:" +
                           EscapeRml(sprKey) + "\" style=\"";
                    rml += imgSty;
                    rml += "\" /></div>";
                }
                rml += "</div></div>";
            }
        }
        if (rml != lastWpnTelRml_) {
            wpnEl->SetInnerRML(rml);
            lastWpnTelRml_ = std::move(rml);
        }
    }

    // (Sections 5/6/8 — BossHP, HitFeedback, XP/Killstreak — are now driven 100% by Open Bridge v2 AS Widgets in #widgets-slot!)
    // (Section 7: Multi-Weapon Selector runs in dedicated UiHost::UpdateWpnSelectorDoc() on wpnselDoc_)

    // 9b. Bottom-Left Division 2 Dual-State Chatbox (SayText + HUD_PRINTTALK)
    if (Rml::Element* chatEl = overlayDoc_->GetElementById("chat-slot")) {
        const float chatW = GetChatWidthDp();
        const float chatSc = GetChatScale();
        char clBuf[24], cbBuf[24], cwBuf[24], csBuf[32];
        std::snprintf(clBuf, sizeof(clBuf), "%.2f%%", GetChatXPercent());
        std::snprintf(cbBuf, sizeof(cbBuf), "%.2f%%", (std::max)(0.0f, 100.0f - GetChatYPercent()));
        std::snprintf(cwBuf, sizeof(cwBuf), "%.0fdp", chatW);
        std::snprintf(csBuf, sizeof(csBuf), "scale(%.2f)", chatSc);
        SetPropCached(chatEl, "chat.l", "left", clBuf);
        SetPropCached(chatEl, "chat.b", "bottom", cbBuf);
        SetPropCached(chatEl, "chat.w", "width", cwBuf);
        SetPropCached(chatEl, "chat.s", "transform", csBuf);

        std::string rml;
        chatVisLines_.clear();
        const double now = hs.elapsedTime;
        bool chatExpandedNow = false;
        bool chatTypingNow = false;
        if (IsChatEnabled()) {
            const auto& sysUi = SystemUiRouter::Instance();
            const bool typing = IsChatInputOpen();
            const bool expanded = typing || ConfigMenu::Instance().IsDragMode() || (now < chatInspectUntil_);
            chatExpandedNow = expanded;
            chatTypingNow = typing;
            if (!expanded) {
                if (chatSelecting_ || chatSelAnchorId_ != 0 || chatSelFocusId_ != 0) {
                    ClearChatSelection();
                }
                if (chatCtxEntryId_ != 0) {
                    CloseChatContextMenu();
                }
                chatHoverLineIdx_ = -1;
            }
            const auto& log = sysUi.GetChatLog();
            const int activeTab = sysUi.GetChatTab();
            const int maxLines = GetChatMaxLines();
            const float fadeSec = GetChatFadeSec();
            const bool neverFade = (fadeSec >= 29.5f);
            const int timeMode = GetChatTimeMode();
            const bool showTime = (timeMode == 2) || (timeMode == 1 && expanded);
            const bool showChan = IsChatChanEnabled();
            const bool showDiamond = IsChatDiamondEnabled();
            const float fontDp = GetChatFontDp();
            const float lineH = fontDp * 1.42f;
            const int idleStyle = GetChatIdleStyle();
            const float chatAlpha = GetChatAlpha();
            const int glowColMode = GetAllyGlowColorMode();

            std::vector<const ChatEntry*> filtered;
            filtered.reserve(log.size());
            for (const auto& entry : log) {
                if (activeTab == 1 && entry.category != ChatCategory::Player) continue;
                if (activeTab == 2 && entry.category != ChatCategory::System) continue;
                filtered.push_back(&entry);
            }

            // Collect visible slice (idle shows recent unfaded lines; expanded shows scrollable window)
            std::vector<const ChatEntry*> visible;
            int totalFiltered = static_cast<int>(filtered.size());
            int maxScrollLimit = (std::max)(0, totalFiltered - maxLines);
            if (!expanded) {
                if (sysUi.GetChatScroll() != 0) SystemUiRouter::Instance().ResetChatScroll();
            } else if (sysUi.GetChatScroll() > maxScrollLimit) {
                SystemUiRouter::Instance().ScrollChat(maxScrollLimit - sysUi.GetChatScroll());
            }
            int scrollOff = expanded ? std::clamp(sysUi.GetChatScroll(), 0, maxScrollLimit) : 0;

            if (expanded) {
                int endIdx = (std::max)(0, totalFiltered - scrollOff);
                int startIdx = (std::max)(0, endIdx - maxLines);
                for (int idx = startIdx; idx < endIdx; ++idx) {
                    visible.push_back(filtered[static_cast<size_t>(idx)]);
                }
            } else {
                for (int idx = (std::max)(0, totalFiltered - maxLines); idx < totalFiltered; ++idx) {
                    const ChatEntry* e = filtered[static_cast<size_t>(idx)];
                    if (!neverFade && (now - e->bornAt) >= static_cast<double>(fadeSec)) {
                        continue;
                    }
                    visible.push_back(e);
                }
            }

            // Normalized selection bounds (ordered monotonically by ChatEntry::id then cp)
            const bool hasSel = expanded && HasChatSelection();
            uint64_t selAId = 0, selBId = 0;
            int selACp = 0, selBCp = 0;
            if (hasSel) {
                if (chatSelAnchorId_ < chatSelFocusId_ ||
                    (chatSelAnchorId_ == chatSelFocusId_ && chatSelAnchorCp_ <= chatSelFocusCp_)) {
                    selAId = chatSelAnchorId_;
                    selACp = chatSelAnchorCp_;
                    selBId = chatSelFocusId_;
                    selBCp = chatSelFocusCp_;
                } else {
                    selAId = chatSelFocusId_;
                    selACp = chatSelFocusCp_;
                    selBId = chatSelAnchorId_;
                    selBCp = chatSelAnchorCp_;
                }
            }

            if (expanded || !visible.empty()) {
                rml += "<div class=\"chat-root\">";
                if (expanded) {
                    rml += "<div id=\"chat-chrome-top\" class=\"chat-chrome-top\">"
                           "<div class=\"chat-chrome-tag\"><span class=\"chat-chrome-dm\"></span><span class=\"chat-chrome-txt\">SHD // COMMS CHANNEL</span></div>"
                           "</div>";
                }

                const char* shellCls = expanded ? "chat-shell expanded"
                                                : ((idleStyle == 1) ? "chat-shell idle-glass" : "chat-shell idle-none");
                rml += "<div id=\"chat-shell\" class=\"";
                rml += shellCls;
                rml += "\">";

                if (expanded || idleStyle == 1) {
                    float bgAlpha = expanded ? chatAlpha : (chatAlpha * 0.56f);
                    int aByte = std::clamp(static_cast<int>(std::lround(bgAlpha * 255.0f)), 32, 240);
                    char bgBuf[80];
                    std::snprintf(bgBuf, sizeof(bgBuf), "background-color: rgba(12, 17, 24, %d);", aByte);
                    if (IsBlurEnabled()) {
                        rml += "<img class=\"frosted-bg\" src=\"$backdrop_blur\" />";
                    }
                    rml += "<div class=\"frosted-bg\" style=\"";
                    rml += bgBuf;
                    rml += "\"></div>";
                }

                rml += "<div class=\"chat-body-wrap\"><div id=\"chat-log-frame\" class=\"chat-log-frame\"><div class=\"chat-lines\">";
                if (visible.empty()) {
                    char empSty[64];
                    std::snprintf(empSty, sizeof(empSty), "font-size: %.1fdp; line-height: %.1fdp; opacity: 0.55;", fontDp, lineH);
                    rml += "<div class=\"chat-line\" style=\"";
                    rml += empSty;
                    rml += "\"><span class=\"chat-text join\">" + TrStr("chat.empty", "\xE6\x9A\x82\xE6\x97\xA0\xE6\xB6\x88\xE6\x81\xAF\xE8\xAE\xB0\xE5\xBD\x95") + "</span></div>";
                } else {
                    chatVisLines_.reserve(visible.size());
                    auto countUtf8Cps = [](const std::string& s) -> int {
                        int cnt = 0;
                        size_t i = 0;
                        const size_t n = s.size();
                        while (i < n) {
                            const unsigned char c = static_cast<unsigned char>(s[i]);
                            size_t adv = 1;
                            if ((c & 0x80) == 0) adv = 1;
                            else if ((c & 0xE0) == 0xC0) adv = 2;
                            else if ((c & 0xF0) == 0xE0) adv = 3;
                            else if ((c & 0xF8) == 0xF0) adv = 4;
                            i = (i + adv <= n) ? (i + adv) : n;
                            ++cnt;
                        }
                        return cnt;
                    };

                    for (size_t vi = 0; vi < visible.size(); ++vi) {
                        const ChatEntry* e = visible[vi];
                        ChatVisLine vl{};
                        vl.entryId = e->id;
                        vl.isPlayer = (e->category == ChatCategory::Player);
                        vl.senderName = e->senderName;
                        vl.bodyText = e->body;
                        vl.extractedLink = ExtractLinkOrSteamId(e->body, vl.extractedIsSteamId);

                        int curCp = 0;
                        auto addSeg = [&](const std::string& txt, bool bold, bool spaceAfter,
                                          float leadDp, float marginRightDp) -> size_t {
                            if (!vl.copyFullText.empty() && !vl.segments.empty() && vl.segments.back().spaceAfter) {
                                vl.copyFullText += ' ';
                            }
                            vl.copyFullText += txt;
                            vl.fullText += txt;
                            const int cps = countUtf8Cps(txt);
                            ChatVisSeg seg{};
                            seg.cpStart = curCp;
                            seg.cpEnd = curCp + cps;
                            seg.bold = bold;
                            seg.spaceAfter = spaceAfter;
                            seg.leadingInlineDp = leadDp;
                            seg.marginRightDp = marginRightDp;
                            curCp += cps;
                            vl.segments.push_back(seg);
                            return vl.segments.size() - 1;
                        };

                        size_t segTime = std::string::npos;
                        size_t segChan = std::string::npos;
                        size_t segName = std::string::npos;
                        size_t segSep = std::string::npos;
                        size_t segBody = std::string::npos;

                        if (showTime && !e->timeStr.empty()) {
                            segTime = addSeg("[" + e->timeStr + "]", false, true, 0.0f, 4.0f);
                        }
                        const char* cCls = (e->category == ChatCategory::System)
                                               ? "sys"
                                               : ((e->subKind == ChatSubKind::Team) ? "team" : "all");
                        const char* cTxt = (e->category == ChatCategory::System)
                                               ? Tr("chat.chan.sys", "\xE7\xB3\xBB\xE7\xBB\x9F")
                                               : ((e->subKind == ChatSubKind::Team)
                                                      ? Tr("chat.chan.team", "\xE5\xB0\x8F\xE9\x98\x9F")
                                                      : Tr("chat.chan.global", "\xE5\x85\xA8\xE5\xB1\x80"));
                        if (showChan) {
                            segChan = addSeg("[" + std::string(cTxt) + "]", true, true, 0.0f, 5.0f);
                        }

                        const bool drawDiamond = (e->category == ChatCategory::Player && showDiamond &&
                                                  e->senderIndex >= 1 && e->senderIndex <= 32);
                        if (e->category == ChatCategory::Player) {
                            std::string dispName = e->isDead
                                                       ? (e->senderName + " " + TrStr("chat.dead_tag", "[\xE9\x98\xB5\xE4\xBA\xA1]"))
                                                       : e->senderName;
                            segName = addSeg(dispName, true, true, drawDiamond ? 12.5f : 0.0f, 3.0f);
                            segSep = addSeg(">", true, true, 0.0f, 5.0f);
                            segBody = addSeg(e->body, false, false, 0.0f, 0.0f);
                        } else {
                            segBody = addSeg(e->body, false, false, 0.0f, 0.0f);
                        }
                        BuildUtf8CpOffsets(vl.fullText, vl.cpByteOffsets);

                        const int totalCp = curCp;
                        int lineSelStart = 0;
                        int lineSelEnd = 0;
                        if (hasSel && vl.entryId >= selAId && vl.entryId <= selBId) {
                            lineSelStart = (vl.entryId == selAId) ? std::clamp(selACp, 0, totalCp) : 0;
                            lineSelEnd = (vl.entryId == selBId) ? std::clamp(selBCp, 0, totalCp) : totalCp;
                        }

                        auto renderSeg = [&](size_t si) -> std::string {
                            const auto& seg = vl.segments[si];
                            const int hiA = (std::max)(seg.cpStart, lineSelStart);
                            const int hiB = (std::min)(seg.cpEnd, lineSelEnd);
                            if (hiA >= hiB) {
                                return EscapeRml(SliceUtf8ByCp(vl.fullText, vl.cpByteOffsets, seg.cpStart, seg.cpEnd));
                            }
                            std::string out;
                            if (seg.cpStart < hiA) {
                                out += EscapeRml(SliceUtf8ByCp(vl.fullText, vl.cpByteOffsets, seg.cpStart, hiA));
                            }
                            out += "<span class=\"chat-sel\">";
                            out += EscapeRml(SliceUtf8ByCp(vl.fullText, vl.cpByteOffsets, hiA, hiB));
                            out += "</span>";
                            if (hiB < seg.cpEnd) {
                                out += EscapeRml(SliceUtf8ByCp(vl.fullText, vl.cpByteOffsets, hiB, seg.cpEnd));
                            }
                            return out;
                        };

                        float lineAlpha = 1.0f;
                        if (!expanded && !neverFade) {
                            double rem = static_cast<double>(fadeSec) - (now - e->bornAt);
                            if (rem < 1.8) {
                                lineAlpha = std::clamp(static_cast<float>(rem / 1.8), 0.0f, 1.0f);
                            }
                        }
                        char lineSty[96];
                        std::snprintf(lineSty, sizeof(lineSty),
                                      "font-size: %.1fdp; line-height: %.1fdp; opacity: %.2f;",
                                      fontDp, lineH, lineAlpha);
                        rml += "<div id=\"chat-line-" + std::to_string(vi) + "\" class=\"chat-line\" style=\"";
                        rml += lineSty;
                        rml += "\">";

                        if (segTime != std::string::npos) {
                            rml += "<span class=\"chat-time\">" + renderSeg(segTime) + "</span>";
                        }
                        if (segChan != std::string::npos) {
                            rml += "<span class=\"chat-chan ";
                            rml += cCls;
                            rml += "\">" + renderSeg(segChan) + "</span>";
                        }

                        if (e->category == ChatCategory::Player) {
                            if (drawDiamond) {
                                SquadColorRgb sc = WorldTracker::GetSquadColor(e->senderIndex, glowColMode);
                                rml += "<span class=\"chat-dm\" style=\"background-color: ";
                                rml += sc.hex;
                                rml += ";\"></span>";
                            }
                            // Preserve authentic Sven Co-op ScoreInfo player chat colors:
                            // Raw ScoreInfo wire byte sends EntityClassification (CLASS_PLAYER=2 is normal co-op default,
                            // NOT Red!). Only CLASS_TEAM1..4 (16..19) carry team / !color chat tint.
                            const char* scNameHex = "#99C2FF"; // Vanilla SC g_ColorPlayer (0.6, 0.75, 1.0)
                            if (e->senderTeam == 16) scNameHex = "#66A3FF";      // CLASS_TEAM1 Blue
                            else if (e->senderTeam == 17) scNameHex = "#FF5959"; // CLASS_TEAM2 Red
                            else if (e->senderTeam == 18) scNameHex = "#FFF056"; // CLASS_TEAM3 Yellow
                            else if (e->senderTeam == 19) scNameHex = "#36F278"; // CLASS_TEAM4 Green
                            rml += "<span class=\"chat-name\" style=\"color: ";
                            rml += scNameHex;
                            rml += ";\">" + renderSeg(segName) + "</span><span class=\"chat-sep\">" + renderSeg(segSep) + "</span>";
                            rml += (e->subKind == ChatSubKind::Team)
                                       ? "<span class=\"chat-text team\">"
                                       : "<span class=\"chat-text player\">";
                            rml += renderSeg(segBody) + "</span>";
                        } else {
                            rml += "<span class=\"chat-text sys\">" + renderSeg(segBody) + "</span>";
                        }
                        rml += "</div>";
                        chatVisLines_.push_back(std::move(vl));
                    }
                }
                rml += "</div>"; // .chat-lines

                if (expanded) {
                    float thumbPct = (totalFiltered > maxLines)
                                         ? std::clamp(static_cast<float>(maxLines) * 100.0f / static_cast<float>(totalFiltered), 16.0f, 100.0f)
                                         : 100.0f;
                    int maxScroll = (std::max)(1, totalFiltered - maxLines);
                    float ratioFromTop = 1.0f - (static_cast<float>(scrollOff) / static_cast<float>(maxScroll));
                    float topPct = (totalFiltered > maxLines) ? std::clamp(ratioFromTop * (100.0f - thumbPct), 0.0f, 100.0f - thumbPct) : 0.0f;
                    char sbSty[64];
                    std::snprintf(sbSty, sizeof(sbSty), "top: %.1f%%; height: %.1f%%;", topPct, thumbPct);
                    rml += "<div class=\"chat-sb-track\"><div class=\"chat-sb-thumb\" style=\"";
                    rml += sbSty;
                    rml += "\"></div></div>";
                }
                rml += "</div>"; // .chat-log-frame

                if (expanded) {
                    rml += "<div class=\"chat-tabs-bar\">";
                    rml += (activeTab == 0)
                               ? ("<div id=\"chat-tab-0\" class=\"chat-tab active\">" + TrStr("chat.tab.all", "\xE5\x85\xA8\xE9\x83\xA8") + "</div>")
                               : ("<div id=\"chat-tab-0\" class=\"chat-tab\">" + TrStr("chat.tab.all", "\xE5\x85\xA8\xE9\x83\xA8") + "</div>");
                    rml += (activeTab == 1)
                               ? ("<div id=\"chat-tab-1\" class=\"chat-tab active\">" + TrStr("chat.tab.player", "\xE7\x8E\xA9\xE5\xAE\xB6") + "</div>")
                               : ("<div id=\"chat-tab-1\" class=\"chat-tab\">" + TrStr("chat.tab.player", "\xE7\x8E\xA9\xE5\xAE\xB6") + "</div>");
                    rml += (activeTab == 2)
                               ? ("<div id=\"chat-tab-2\" class=\"chat-tab sys-tab active\">" + TrStr("chat.tab.sys", "\xE7\xB3\xBB\xE7\xBB\x9F") + "</div>")
                               : ("<div id=\"chat-tab-2\" class=\"chat-tab sys-tab\">" + TrStr("chat.tab.sys", "\xE7\xB3\xBB\xE7\xBB\x9F") + "</div>");
                    rml += "</div>";
                }

                rml += "</div></div>"; // .chat-body-wrap, .chat-shell

                if (expanded) {
                    // Input dock sits cleanly BELOW the frosted chat shell so VGUI2 ChatInputLine & Chinese IME
                    // candidate box render crisply on top of #chat-input-slot with zero blur overlap!
                    rml += "<div class=\"chat-input-dock\"><div class=\"chat-input-row\">"
                           "<div id=\"chat-input-slot\"></div>";
                    rml += typing
                               ? "<div id=\"chat-btn-send\" class=\"chat-send-box\">Enter</div>"
                               : ("<div id=\"chat-btn-send\" class=\"chat-send-box\">" + TrStr("chat.send_btn", "\xE5\x8F\x91\xE8\xA8\x80 (Y)") + "</div>");
                    rml += "</div><div class=\"chat-footer-tip\">";
                    if (now < chatCopyToastUntil_ && !chatCopyToastText_.empty()) {
                        rml += "<span class=\"chat-copy-toast\"><span class=\"chat-copy-dm\"></span>" + EscapeRml(chatCopyToastText_) + "</span>";
                    } else if (hasSel) {
                        rml += "<span class=\"chat-sel-tip\">" + TrStr("chat.sel_hint", "Ctrl+C \xE5\xA4\x8D\xE5\x88\xB6\xE9\x80\x89\xE4\xB8\xAD") + "</span>";
                    } else {
                        rml += "<span></span>";
                    }
                    rml += "<span>" + TrStr("chat.footer_send", "Enter \xE5\x8F\x91\xE9\x80\x81") + "</span>"
                           "</div></div>";
                }

                rml += "</div>"; // .chat-root
            }
        }
        bool chatDomRebuilt = false;
        if (rml != lastChatRml_) {
            chatEl->SetInnerRML(rml);
            lastChatRml_ = std::move(rml);
            chatDomRebuilt = true;
        }

        // Smooth dual-state expand / collapse animation for chatbox chrome & frosted shell
        const float chatDt = std::clamp(hs.deltaTime, 0.001f, 0.05f);
        if (chatExpandedNow) {
            chatExpandAnim_ = (std::min)(1.0f, chatExpandAnim_ + chatDt * 6.5f);
        } else {
            chatExpandAnim_ = (std::max)(0.0f, chatExpandAnim_ - chatDt * 7.5f);
        }
        const float cInv = 1.0f - chatExpandAnim_;
        const float cEase = 1.0f - cInv * cInv * cInv;
        if (chatExpandedNow) {
            if (Rml::Element* topChrome = overlayDoc_->GetElementById("chat-chrome-top")) {
                char opB[20], tfB[48];
                std::snprintf(opB, sizeof(opB), "%.2f", cEase);
                if (chatExpandAnim_ >= 0.995f) {
                    std::snprintf(tfB, sizeof(tfB), "none");
                } else {
                    std::snprintf(tfB, sizeof(tfB), "translateY(%.1fdp)", (1.0f - cEase) * 6.0f);
                }
                if (chatDomRebuilt) {
                    topChrome->SetProperty("opacity", opB);
                    topChrome->SetProperty("transform", tfB);
                    propCache_["chat.top.o"] = opB;
                    propCache_["chat.top.tf"] = tfB;
                } else {
                    SetPropCached(topChrome, "chat.top.o", "opacity", opB);
                    SetPropCached(topChrome, "chat.top.tf", "transform", tfB);
                }
            }
            if (Rml::Element* shellEl = overlayDoc_->GetElementById("chat-shell")) {
                char opB[20], tfB[48];
                std::snprintf(opB, sizeof(opB), "%.2f", 0.55f + 0.45f * cEase);
                if (chatExpandAnim_ >= 0.995f) {
                    std::snprintf(tfB, sizeof(tfB), "none");
                } else {
                    std::snprintf(tfB, sizeof(tfB), "translateY(%.1fdp)", (1.0f - cEase) * 5.0f);
                }
                if (chatDomRebuilt) {
                    shellEl->SetProperty("opacity", opB);
                    shellEl->SetProperty("transform", tfB);
                    propCache_["chat.sh.o"] = opB;
                    propCache_["chat.sh.tf"] = tfB;
                } else {
                    SetPropCached(shellEl, "chat.sh.o", "opacity", opB);
                    SetPropCached(shellEl, "chat.sh.tf", "transform", tfB);
                }
            }
        }

        // 9c. Chat Right-Click Tactical Copy Context Menu (Top-Level Fixed Overlay)
        if (Rml::Element* ctxEl = overlayDoc_->GetElementById("chat-ctx-slot")) {
            std::string ctxRml;
            if (IsChatEnabled() && chatExpandedNow && chatTypingNow && chatCtxEntryId_ != 0) {
                const ChatVisLine* targetLine = nullptr;
                for (const auto& vl : chatVisLines_) {
                    if (vl.entryId == chatCtxEntryId_) {
                        targetLine = &vl;
                        break;
                    }
                }
                if (!targetLine) {
                    CloseChatContextMenu();
                } else {
                    const int menuW = 186;
                    const int itemCount = (HasChatSelection() ? 1 : 0) + 1 + (targetLine->isPlayer ? 2 : 0) +
                                          (!targetLine->extractedLink.empty() ? 1 : 0);
                    const int menuH = 30 + itemCount * 29;
                    const int clampedX = std::clamp(chatCtxX_, 8, (std::max)(8, chatLastUiW_ - menuW - 8));
                    const int clampedY = std::clamp(chatCtxY_, 8, (std::max)(8, chatLastUiH_ - menuH - 8));
                    char posSty[80];
                    std::snprintf(posSty, sizeof(posSty), "left: %dpx; top: %dpx;", clampedX, clampedY);

                    ctxRml += "<div id=\"chat-ctx-menu\" style=\"";
                    ctxRml += posSty;
                    ctxRml += "\">";
                    ctxRml += "<div class=\"chat-ctx-head\"><span class=\"chat-ctx-dm\"></span><span class=\"chat-ctx-title\">";
                    if (targetLine->isPlayer && !targetLine->senderName.empty()) {
                        ctxRml += EscapeRml(targetLine->senderName);
                    } else {
                        ctxRml += "SHD // COMMS";
                    }
                    ctxRml += "</span></div>";

                    if (HasChatSelection()) {
                        ctxRml += "<div id=\"chat-ctx-copy-sel\" class=\"chat-ctx-btn primary\"><span>" +
                                  TrStr("chat.ctx.copy_sel", "\xE5\xA4\x8D\xE5\x88\xB6\xE9\x80\x89\xE4\xB8\xAD\xE6\x96\x87\xE6\x9C\xAC") +
                                  "</span><span class=\"chat-ctx-kbd\">Ctrl+C</span></div>";
                    }
                    ctxRml += "<div id=\"chat-ctx-copy-line\" class=\"chat-ctx-btn\"><span>" +
                              TrStr("chat.ctx.copy_line", "\xE5\xA4\x8D\xE5\x88\xB6\xE6\x95\xB4\xE6\x9D\xA1\xE6\xB6\x88\xE6\x81\xAF") +
                              "</span></div>";
                    if (targetLine->isPlayer) {
                        ctxRml += "<div id=\"chat-ctx-copy-body\" class=\"chat-ctx-btn\"><span>" +
                                  TrStr("chat.ctx.copy_body", "\xE4\xBB\x85\xE5\xA4\x8D\xE5\x88\xB6\xE6\xB6\x88\xE6\x81\xAF\xE6\xAD\xA3\xE6\x96\x87") +
                                  "</span></div>";
                        if (!targetLine->senderName.empty()) {
                            ctxRml += "<div id=\"chat-ctx-copy-name\" class=\"chat-ctx-btn\"><span>" +
                                      TrStr("chat.ctx.copy_name", "\xE5\xA4\x8D\xE5\x88\xB6\xE7\x8E\xA9\xE5\xAE\xB6\xE5\x90\x8D") +
                                      "</span></div>";
                        }
                    }
                    if (!targetLine->extractedLink.empty()) {
                        const std::string linkLbl = targetLine->extractedIsSteamId
                                                        ? TrStr("chat.ctx.copy_steamid", "\xE5\xA4\x8D\xE5\x88\xB6 SteamID")
                                                        : TrStr("chat.ctx.copy_link", "\xE5\xA4\x8D\xE5\x88\xB6\xE9\x93\xBE\xE6\x8E\xA5");
                        ctxRml += "<div id=\"chat-ctx-copy-link\" class=\"chat-ctx-btn accent\"><span>" +
                                  linkLbl + "</span></div>";
                    }
                    ctxRml += "</div>";
                }
            }
            bool ctxRebuilt = false;
            if (ctxRml != lastChatCtxRml_) {
                ctxEl->SetInnerRML(ctxRml);
                lastChatCtxRml_ = std::move(ctxRml);
                ctxRebuilt = true;
            }
            if (chatCtxEntryId_ != 0) {
                if (Rml::Element* cmEl = overlayDoc_->GetElementById("chat-ctx-menu")) {
                    const float ct = std::clamp(static_cast<float>(now - chatCtxOpenAt_) / 0.12f, 0.0f, 1.0f);
                    const float cinv = 1.0f - ct;
                    const float ce = 1.0f - cinv * cinv * cinv;
                    char opB[20], tfB[64];
                    std::snprintf(opB, sizeof(opB), "%.2f", ce);
                    if (ct >= 0.995f) {
                        std::snprintf(tfB, sizeof(tfB), "none");
                    } else {
                        std::snprintf(tfB, sizeof(tfB), "translateY(%.1fdp) scale(%.3f)", -5.0f * (1.0f - ce), 0.96f + 0.04f * ce);
                    }
                    if (ctxRebuilt) {
                        cmEl->SetProperty("opacity", opB);
                        cmEl->SetProperty("transform", tfB);
                        propCache_["chat.ctx.o"] = opB;
                        propCache_["chat.ctx.tf"] = tfB;
                    } else {
                        SetPropCached(cmEl, "chat.ctx.o", "opacity", opB);
                        SetPropCached(cmEl, "chat.ctx.tf", "transform", tfB);
                    }
                }
            }
        }
    }

    // 10. Division 2 Pickup Feed (Auto Right-Aligned Bottom-Right below Squad Roster, or Left-Aligned if dragged left!)
    if (Rml::Element* pickEl = overlayDoc_->GetElementById("pickup-slot")) {
        const float px = GetPickupXPercent();
        const bool alignRight = (px >= 50.0f);
        char pxBuf[24], pbBuf[24], psBuf[32];
        std::snprintf(pbBuf, sizeof(pbBuf), "%.2f%%", (std::max)(0.0f, 100.0f - GetPickupYPercent()));
        std::snprintf(psBuf, sizeof(psBuf), "scale(%.2f)", GetPickupScale());
        if (alignRight) {
            std::snprintf(pxBuf, sizeof(pxBuf), "%.2f%%", (std::max)(0.0f, 100.0f - px));
            RemovePropCached(pickEl, "pick.l", "left");
            SetPropCached(pickEl, "pick.r", "right", pxBuf);
            SetPropCached(pickEl, "pick.to", "transform-origin", "right bottom");
        } else {
            std::snprintf(pxBuf, sizeof(pxBuf), "%.2f%%", px);
            RemovePropCached(pickEl, "pick.r", "right");
            SetPropCached(pickEl, "pick.l", "left", pxBuf);
            SetPropCached(pickEl, "pick.to", "transform-origin", "left bottom");
        }
        SetPropCached(pickEl, "pick.b", "bottom", pbBuf);
        SetPropCached(pickEl, "pick.s", "transform", psBuf);

        std::string rml;
        if (IsPickupFeedEnabled() && !hs.pickups.empty()) {
            const double now = hs.elapsedTime;
            rml += alignRight ? "<div class=\"pickup-wrap align-right\">" : "<div class=\"pickup-wrap\">";
            // Keep at most 4 crisp rows simultaneously so Bottom-Right Pickup Feed never bumps into Squad Roster above
            const size_t startIdx = (hs.pickups.size() > 4) ? (hs.pickups.size() - 4) : 0;
            for (size_t pi = startIdx; pi < hs.pickups.size(); ++pi) {
                const auto& p = hs.pickups[pi];
                const double rem = p.expireAt - now;
                if (rem <= 0.0) continue;

                const double bornAge = (std::max)(0.0, now - p.bornAt);
                const float inT = std::clamp(static_cast<float>(bornAge / 0.14), 0.0f, 1.0f);
                const float invT = 1.0f - inT;
                const float slideX = (alignRight ? 1.0f : -1.0f) * (invT * invT * invT) * 16.0f;
                const float alphaIn = std::clamp(static_cast<float>(bornAge / 0.10), 0.0f, 1.0f);
                const float alphaOut = (rem < 0.24) ? std::clamp(static_cast<float>(rem / 0.24), 0.0f, 1.0f) : 1.0f;
                const float alpha = (std::min)(alphaIn, alphaOut);

                const char* kindCls = "item";
                if (p.kind == PickupKind::Weapon) kindCls = "wpn";
                else if (p.kind == PickupKind::Ammo) kindCls = "ammo";
                else if (p.kind == PickupKind::Armor) kindCls = "armor";
                else if (p.kind == PickupKind::Medkit) kindCls = "med";

                char rowSty[80];
                std::snprintf(rowSty, sizeof(rowSty), "opacity: %.2f; transform: translateX(%.1fdp);", alpha, slideX);
                rml += "<div class=\"pickup-row ";
                rml += kindCls;
                rml += "\" style=\"";
                rml += rowSty;
                rml += "\"><div class=\"pickup-left\">";

                bool drewWpnSil = false;
                std::string sprName = p.spriteName;
                std::string dispLabel = p.label;
                // Auto-heal out-of-order third-party WeapPickup -> CustWeapon/WeaponSpr packets dynamically
                if (p.kind == PickupKind::Weapon && p.key.rfind("wpn:", 0) == 0) {
                    int wpnId = std::atoi(p.key.c_str() + 4);
                    if (wpnId > 0) {
                        std::string liveLbl, liveSpr;
                        if (WeaponSelector::Instance().GetWeaponDisplayAndSprite(wpnId, liveLbl, liveSpr)) {
                            if (!liveLbl.empty()) dispLabel = liveLbl;
                            if (!liveSpr.empty()) sprName = liveSpr;
                        }
                    }
                }
                if (p.kind == PickupKind::Weapon && !sprName.empty() && renderInterface_ && renderInterface_->IsReady()) {
                    if (const CachedWeaponIcon* icon = WeaponIconCache::Instance().GetOrLoad(renderInterface_->GetGl(), sprName)) {
                        if (icon->texId) {
                            float aspect = (icon->height > 0)
                                               ? (static_cast<float>(icon->width) / static_cast<float>(icon->height))
                                               : 2.8f;
                            float ih = 24.0f;
                            float iw = ih * aspect;
                            if (iw > 88.0f) {
                                iw = 88.0f;
                                ih = iw / (std::max)(aspect, 0.5f);
                            } else if (iw < 26.0f) {
                                iw = 26.0f;
                            }
                            char wBuf[48];
                            std::snprintf(wBuf, sizeof(wBuf), "width: %.1fdp; height: %.1fdp;", iw, ih);
                            rml += "<img class=\"pickup-wpn-sil\" src=\"$wpn_icon:" + EscapeRml(sprName) + "\" style=\"";
                            rml += wBuf;
                            rml += "\" />";
                            drewWpnSil = true;
                        }
                    }
                }
                if (!drewWpnSil) {
                    std::string ico = p.iconPath.empty() ? "../icons/icon_item.tga" : p.iconPath;
                    rml += "<img class=\"pickup-ico\" src=\"" + EscapeRml(ico) + "\" />";
                }

                if (dispLabel.size() > 18) dispLabel.resize(18);
                rml += "<span class=\"pickup-name\">" + EscapeRml(dispLabel) + "</span></div>";

                // Merge pop scale on consolidated pickups (140ms spring pop)
                const double updAge = (std::max)(0.0, now - p.updatedAt);
                const bool wasMerged = (p.updatedAt > p.bornAt + 0.01);
                float popScale = 1.0f;
                if (wasMerged && updAge < 0.16) {
                    popScale = 1.0f + 0.18f * (1.0f - static_cast<float>(updAge / 0.16));
                }
                std::string amtStr = (p.kind == PickupKind::Weapon && p.amount <= 1)
                                         ? "NEW"
                                         : ("+" + std::to_string(p.amount));
                if (popScale > 1.005f) {
                    char popSty[48];
                    std::snprintf(popSty, sizeof(popSty), "transform: scale(%.2f);", popScale);
                    rml += "<span class=\"pickup-amt\" style=\"";
                    rml += popSty;
                    rml += "\">" + amtStr + "</span>";
                } else {
                    rml += "<span class=\"pickup-amt\">" + amtStr + "</span>";
                }
                rml += "</div>";
            }
            rml += "</div>";
        }
        if (rml != lastPickupRml_) {
            pickEl->SetInnerRML(rml);
            lastPickupRml_ = std::move(rml);
        }
    }

    UpdateSquadDom();
    UpdateScoreboardDom();
}

void UiHost::ReleaseTextMenuMouse() {
    tmenuReleaseGraceUntil_ = -100.0;
    if (!tmenuMouseActive_) return;
    tmenuMouseActive_ = false;
    tmenuMouseDown_ = false;
    if (overlayDoc_) {
        if (tmenuHoverSlot_ > 0) {
            if (Rml::Element* prev = overlayDoc_->GetElementById("tmenu-slot-" + std::to_string(tmenuHoverSlot_))) {
                prev->SetClass("hover", false);
            }
            tmenuHoverSlot_ = 0;
        }
        if (voteHoverBtn_ > 0) {
            const char* vid = (voteHoverBtn_ == 1) ? "vote-btn-yes" : "vote-btn-no";
            if (Rml::Element* prev = overlayDoc_->GetElementById(vid)) {
                prev->SetClass("hover", false);
            }
            voteHoverBtn_ = 0;
        }
        if (chatHoverTab_ >= 0) {
            if (Rml::Element* prev = overlayDoc_->GetElementById("chat-tab-" + std::to_string(chatHoverTab_))) {
                prev->SetClass("hover", false);
            }
            chatHoverTab_ = -1;
        }
        if (chatHoverBtn_ > 0) {
            if (Rml::Element* e = overlayDoc_->GetElementById("chat-btn-min")) e->SetClass("hover", false);
            if (Rml::Element* e = overlayDoc_->GetElementById("chat-btn-close")) e->SetClass("hover", false);
            if (Rml::Element* e = overlayDoc_->GetElementById("chat-btn-send")) e->SetClass("hover", false);
            chatHoverBtn_ = 0;
        }
        if (Rml::Element* cur = overlayDoc_->GetElementById("tmenu-cursor")) {
            cur->SetClass("hidden", true);
        }
    }
    if (!ConfigMenu::Instance().IsOpen()) {
        TmSdlShowCursor(1);
        if (g_engfuncs.pfnSetMouseEnable) g_engfuncs.pfnSetMouseEnable(1);
        if (tmenuWasSdlRelative_) TmSdlSetRelativeMouseMode(1);
        if (g_exportfuncs.IN_ActivateMouse) g_exportfuncs.IN_ActivateMouse();
        if (g_exportfuncs.IN_Accumulate) g_exportfuncs.IN_Accumulate();
        if (g_exportfuncs.IN_ClearStates) g_exportfuncs.IN_ClearStates();
        TmSdlDrainRelativeMotion();
    }
}

bool UiHost::HandleTextMenuMouseClick(bool down) {
    if (!tmenuMouseActive_) return false;
    if (tmenuMouseDown_ == down) return true;
    tmenuMouseDown_ = down;
    if (down) {
        if (chatHoverTab_ >= 0 && chatHoverTab_ <= 2) {
            SystemUiRouter::Instance().SetChatTab(chatHoverTab_);
            return true;
        }
        if (chatHoverBtn_ == 1) {
            chatInspectUntil_ = -100.0;
            SystemUiRouter::Instance().ResetChatScroll();
            return true;
        }
        if (chatHoverBtn_ == 2) {
            if (!IsChatInputOpen() && g_engfuncs.pfnClientCmd) {
                ReleaseTextMenuMouse();
                g_engfuncs.pfnClientCmd("messagemode\n");
            }
            return true;
        }
        if (voteHoverBtn_ == 1 || voteHoverBtn_ == 2) {
            SystemUiRouter::Instance().CastVote(voteHoverBtn_ == 1);
            return true;
        }
        if (tmenuHoverSlot_ >= 1 && tmenuHoverSlot_ <= 10) {
            if (SystemUiRouter::Instance().SelectMenuSlot(tmenuHoverSlot_)) {
                // Keep Hold-Alt mouse mode seamlessly alive for 250ms across server sub-menu transitions
                // (prevents cursor snap / release-flicker when clicking through multi-page menus!)
                tmenuReleaseGraceUntil_ = GetHudState().elapsedTime + 0.25;
            }
        }
    }
    return true;
}

void UiHost::HandleTextMenuMouseState(int mstate) {
    if (!tmenuMouseActive_) return;
    bool leftDown = (mstate & 1) != 0;
    if (leftDown != tmenuMouseDown_) {
        HandleTextMenuMouseClick(leftDown);
    }
}

void UiHost::EnsureWselCardPool(size_t needed) {
    if (!wpnselDoc_ || !wselGridEl_) return;
    while (wselCards_.size() < needed) {
        WselCardDom c{};
        c.card = wselGridEl_->AppendChild(wpnselDoc_->CreateElement("div"));
        c.card->SetClassNames("wsel-card hidden");

        c.eqBar = c.card->AppendChild(wpnselDoc_->CreateElement("div"));
        c.eqBar->SetClassNames("wsel-eq-bar");

        Rml::Element* tileTop = c.card->AppendChild(wpnselDoc_->CreateElement("div"));
        tileTop->SetClassNames("wsel-tile-top");

        c.selFlash = tileTop->AppendChild(wpnselDoc_->CreateElement("div"));
        c.selFlash->SetClassNames("wsel-sel-flash");

        c.iconImg = tileTop->AppendChild(wpnselDoc_->CreateElement("img"));
        c.iconImg->SetClassNames("wsel-icon hidden");

        c.fallbackEl = tileTop->AppendChild(wpnselDoc_->CreateElement("span"));
        c.fallbackEl->SetClassNames("wsel-icon-fallback hidden");
        c.fallbackTxt = rmlui_dynamic_cast<Rml::ElementText*>(
            c.fallbackEl->AppendChild(wpnselDoc_->CreateTextNode("")));

        Rml::Element* nameEl = tileTop->AppendChild(wpnselDoc_->CreateElement("span"));
        nameEl->SetClassNames("wsel-name-tag");
        c.nameTxt = rmlui_dynamic_cast<Rml::ElementText*>(
            nameEl->AppendChild(wpnselDoc_->CreateTextNode("")));

        c.idxEl = tileTop->AppendChild(wpnselDoc_->CreateElement("span"));
        c.idxEl->SetClassNames("wsel-idx-tag hidden");
        c.idxTxt = rmlui_dynamic_cast<Rml::ElementText*>(
            c.idxEl->AppendChild(wpnselDoc_->CreateTextNode("")));

        Rml::Element* tileBot = c.card->AppendChild(wpnselDoc_->CreateElement("div"));
        tileBot->SetClassNames("wsel-tile-bot");

        c.clipEl = tileBot->AppendChild(wpnselDoc_->CreateElement("span"));
        c.clipEl->SetClassNames("wsel-clip hidden");
        c.clipTxt = rmlui_dynamic_cast<Rml::ElementText*>(
            c.clipEl->AppendChild(wpnselDoc_->CreateTextNode("")));

        c.resEl = tileBot->AppendChild(wpnselDoc_->CreateElement("span"));
        c.resEl->SetClassNames("wsel-res hidden");
        c.resTxt = rmlui_dynamic_cast<Rml::ElementText*>(
            c.resEl->AppendChild(wpnselDoc_->CreateTextNode("")));

        c.altEl = tileBot->AppendChild(wpnselDoc_->CreateElement("span"));
        c.altEl->SetClassNames("wsel-alt hidden");
        c.altTxt = rmlui_dynamic_cast<Rml::ElementText*>(
            c.altEl->AppendChild(wpnselDoc_->CreateTextNode("")));

        wselCards_.push_back(std::move(c));
    }
}

void UiHost::UpdateWpnSelectorDoc(bool canShow, bool& docShownThisFrame) {
    if (!wpnselDoc_ || !wselRootEl_ || !wselGridEl_) return;

    const auto& ws = WeaponSelector::Instance();
    const bool wantShow = canShow && IsWeaponSelectorEnabled() && ws.IsVisibleForRender();
    if (!wantShow) {
        if (wpnselDoc_->IsVisible()) wpnselDoc_->Hide();
        return;
    }

    const uint32_t gVer = ws.GetGridVersion();
    const uint32_t sVer = ws.GetSelectionVersion();
    const int cols = GetWeaponSelectorCols();
    const int lang = IsChineseLang() ? 1 : 0;

    auto applySelection = [&](int newIdx) {
        if (newIdx < 0 || newIdx >= lastWselTotal_) newIdx = (lastWselTotal_ > 0) ? 0 : -1;
        if (newIdx != lastWselHighlightIdx_) {
            if (lastWselHighlightIdx_ >= 0 && static_cast<size_t>(lastWselHighlightIdx_) < wselCards_.size()) {
                auto& prev = wselCards_[static_cast<size_t>(lastWselHighlightIdx_)];
                if (prev.selected) {
                    prev.card->SetClass("selected", false);
                    prev.selected = false;
                }
                if (prev.card) prev.card->SetProperty("transform", "none");
                if (prev.selFlash) prev.selFlash->SetProperty("display", "none");
            }
            if (newIdx >= 0 && static_cast<size_t>(newIdx) < wselCards_.size()) {
                auto& cur = wselCards_[static_cast<size_t>(newIdx)];
                if (!cur.selected) {
                    cur.card->SetClass("selected", true);
                    cur.selected = true;
                }
                wselSelChangedAt_ = GetHudState().elapsedTime;
                wselFlashIdx_ = newIdx;
            }
            lastWselHighlightIdx_ = newIdx;
        }

        if (wselFootPosTxt_ && lastWselTotal_ > 0 && newIdx >= 0) {
            const int dispSlot = (lastWselSlot_ == 9) ? 0 : (lastWselSlot_ + 1);
            std::string footPos = TrStr("wsel.slot", "\xE6\xA7\xBD\xE4\xBD\x8D") + " " + std::to_string(dispSlot) +
                                  " | " + TrStr("wsel.weapon", "\xE6\xAD\xA6\xE5\x99\xA8") + " " + std::to_string(newIdx + 1) +
                                  " / " + std::to_string(lastWselTotal_);
            if (footPos != lastWselFootPos_) {
                wselFootPosTxt_->SetText(footPos);
                lastWselFootPos_ = std::move(footPos);
            }
        }
    };

    if (gVer != lastWselGridVer_ || cols != lastWselCols_ || lang != lastWselLang_) {
        const WeaponSelectorView view = ws.BuildView();
        lastWselGridVer_ = gVer;
        lastWselSelVer_ = sVer;
        lastWselCols_ = cols;
        lastWselLang_ = lang;

        if (!view.visible || view.windowItems.empty()) {
            lastWselTotal_ = 0;
            wselSlotWeaponIds_.clear();
            if (wpnselDoc_->IsVisible()) wpnselDoc_->Hide();
            return;
        }

        // 1. Update 10 static slot tabs in-place
        for (int s = 0; s < 10; ++s) {
            auto& td = wselTabs_[s];
            if (!td.tab) continue;
            const int cnt = view.slotCounts[static_cast<size_t>(s)];
            const int st = (s == view.selectedSlot) ? 2 : ((cnt > 0) ? 1 : 0);
            if (st != td.lastState) {
                td.tab->SetClass("active", st == 2);
                td.tab->SetClass("has", st == 1);
                td.tab->SetClass("empty", st == 0);
                td.lastState = st;
            }
            if (cnt != td.lastCount && td.badge) {
                if (cnt > 1) {
                    if (td.badgeTxt) td.badgeTxt->SetText(std::to_string(cnt));
                    td.badge->SetClass("hidden", false);
                } else {
                    td.badge->SetClass("hidden", true);
                }
                td.lastCount = cnt;
            }
        }

        // 2. Grow-only reusable card pool (supports unlimited slot/position conflict weapons with zero DOM destroy!)
        const size_t total = view.windowItems.size();
        EnsureWselCardPool(total);

        const int usedCols = static_cast<int>((std::min)(total, static_cast<size_t>(cols)));
        char gwBuf[24];
        std::snprintf(gwBuf, sizeof(gwBuf), "%ddp", usedCols * 128 + 4);
        SetPropCached(wselGridEl_, "wsel.gw", "width", gwBuf);

        wselSlotWeaponIds_.resize(total);
        for (size_t i = 0; i < total; ++i) {
            const auto& w = view.windowItems[i];
            auto& c = wselCards_[i];
            wselSlotWeaponIds_[i] = w.id;

            if (!c.visible) {
                c.card->SetClass("hidden", false);
                c.visible = true;
            }
            if (c.equipped != w.isActive) {
                c.card->SetClass("equipped", w.isActive);
                c.eqBar->SetClass("on", w.isActive);
                c.equipped = w.isActive;
            }
            const bool emptyAmmo = !w.hasAmmo;
            if (c.emptyAmmo != emptyAmmo) {
                c.card->SetClass("empty-ammo", emptyAmmo);
                c.emptyAmmo = emptyAmmo;
            }

            const CachedWeaponIcon* icon = nullptr;
            if (renderInterface_ && renderInterface_->IsReady() && !w.spriteName.empty()) {
                icon = WeaponIconCache::Instance().GetOrLoad(renderInterface_->GetGl(), w.spriteName);
            }
            if (icon && icon->texId) {
                if (!c.hasIcon) {
                    c.iconImg->SetClass("hidden", false);
                    c.fallbackEl->SetClass("hidden", true);
                    c.hasIcon = true;
                }
                const std::string src = "$wpn_icon:" + w.spriteName;
                if (src != c.imgSrc) {
                    c.iconImg->SetAttribute("src", src);
                    c.imgSrc = src;
                }
                float aspect = (icon->height > 0)
                                   ? (static_cast<float>(icon->width) / static_cast<float>(icon->height))
                                   : 3.0f;
                float ih = 27.0f;
                float iw = ih * aspect;
                if (iw > 102.0f) {
                    iw = 102.0f;
                    ih = iw / (std::max)(aspect, 0.4f);
                }
                char wBuf[20], hBuf[20];
                std::snprintf(wBuf, sizeof(wBuf), "%.1fdp", iw);
                std::snprintf(hBuf, sizeof(hBuf), "%.1fdp", ih);
                if (c.imgW != wBuf) {
                    c.iconImg->SetProperty("width", wBuf);
                    c.imgW = wBuf;
                }
                if (c.imgH != hBuf) {
                    c.iconImg->SetProperty("height", hBuf);
                    c.imgH = hBuf;
                }
            } else {
                if (c.hasIcon || c.fallbackStr.empty()) {
                    c.iconImg->SetClass("hidden", true);
                    c.fallbackEl->SetClass("hidden", false);
                    c.hasIcon = false;
                }
                std::string fb = w.displayName.substr(0, 6);
                if (fb != c.fallbackStr) {
                    if (c.fallbackTxt) c.fallbackTxt->SetText(fb);
                    c.fallbackStr = std::move(fb);
                }
            }

            if (w.displayName != c.nameStr) {
                if (c.nameTxt) c.nameTxt->SetText(w.displayName);
                c.nameStr = w.displayName;
            }

            std::string idxStr = (total > 1) ? ("#" + std::to_string(i + 1)) : std::string();
            if (idxStr != c.idxStr) {
                if (idxStr.empty()) {
                    c.idxEl->SetClass("hidden", true);
                } else {
                    if (c.idxTxt) c.idxTxt->SetText(idxStr);
                    c.idxEl->SetClass("hidden", false);
                }
                c.idxStr = std::move(idxStr);
            }

            std::string clipStr, resStr, altStr;
            if (w.ammoType >= 0 || w.clip >= 0) {
                if (w.clip >= 0) {
                    clipStr = std::to_string(w.clip);
                    if (w.ammoType >= 0) resStr = "/" + std::to_string(w.reserveAmmo);
                } else if (w.ammoType >= 0) {
                    clipStr = std::to_string(w.reserveAmmo);
                }
                if (w.ammo2Type >= 0) {
                    altStr = "+" + std::to_string(w.reserveAmmo2);
                }
            } else {
                resStr = "MELEE";
            }

            if (clipStr != c.clipStr) {
                if (clipStr.empty()) {
                    c.clipEl->SetClass("hidden", true);
                } else {
                    if (c.clipTxt) c.clipTxt->SetText(clipStr);
                    c.clipEl->SetClass("hidden", false);
                }
                c.clipStr = std::move(clipStr);
            }
            if (resStr != c.resStr) {
                if (resStr.empty()) {
                    c.resEl->SetClass("hidden", true);
                } else {
                    if (c.resTxt) c.resTxt->SetText(resStr);
                    c.resEl->SetClass("hidden", false);
                }
                c.resStr = std::move(resStr);
            }
            if (altStr != c.altStr) {
                if (altStr.empty()) {
                    c.altEl->SetClass("hidden", true);
                } else {
                    if (c.altTxt) c.altTxt->SetText(altStr);
                    c.altEl->SetClass("hidden", false);
                }
                c.altStr = std::move(altStr);
            }
        }

        // Hide any surplus pooled cards without destroying them
        for (size_t i = total; i < wselCards_.size(); ++i) {
            auto& c = wselCards_[i];
            if (c.visible) {
                c.card->SetClass("hidden", true);
                c.visible = false;
            }
            if (c.selected) {
                c.card->SetClass("selected", false);
                c.selected = false;
            }
        }

        // 3. Footer visibility & bilingual hint text
        if (wselFootEl_) {
            const bool showFoot = (view.totalInSlot > 1 || !view.fastFlash);
            wselFootEl_->SetClass("hidden", !showFoot);
        }
        if (wselFootHintEl_) {
            wselFootHintEl_->SetClass("hidden", view.fastFlash);
            if (!view.fastFlash && wselFootHintTxt_) {
                std::string hint = TrStr("wsel.hint", "\xE5\xB7\xA6\xE9\x94\xAE\xE8\xA3\x85\xE5\xA4\x87 \xC2\xB7 \xE6\xBB\x9A\xE8\xBD\xAE\xE6\x88\x96\xE6\x95\xB0\xE5\xAD\x97\xE5\x88\x87\xE6\x8D\xA2 \xC2\xB7 \xE5\x8F\xB3\xE9\x94\xAE\xE5\x8F\x96\xE6\xB6\x88");
                if (hint != lastWselFootHint_) {
                    wselFootHintTxt_->SetText(hint);
                    lastWselFootHint_ = std::move(hint);
                }
            }
        }

        lastWselSlot_ = view.selectedSlot;
        lastWselTotal_ = view.totalInSlot;
        lastWselFootPos_.clear();
        applySelection(view.windowHighlightIdx);
    } else if (sVer != lastWselSelVer_) {
        // Ultra-fast same-slot scroll path: ZERO BuildView, ZERO sorting, ZERO allocations!
        lastWselSelVer_ = sVer;
        const int targetId = ws.GetSelectedWeaponId();
        int newIdx = 0;
        for (size_t i = 0; i < wselSlotWeaponIds_.size(); ++i) {
            if (wselSlotWeaponIds_[i] == targetId) {
                newIdx = static_cast<int>(i);
                break;
            }
        }
        applySelection(newIdx);
    }

    if (lastWselTotal_ <= 0) {
        if (wpnselDoc_->IsVisible()) wpnselDoc_->Hide();
        return;
    }

    if (!wpnselDoc_->IsVisible()) {
        wpnselDoc_->Show();
        docShownThisFrame = true;
    }

    // Crisp 0.11s in-place lock-on flash + subtle vertical detent nudge (zero horizontal drift!)
    if (wselFlashIdx_ >= 0 && static_cast<size_t>(wselFlashIdx_) < wselCards_.size()) {
        auto& fc = wselCards_[static_cast<size_t>(wselFlashIdx_)];
        const float fAge = static_cast<float>(GetHudState().elapsedTime - wselSelChangedAt_);
        if (fAge >= 0.0f && fAge < 0.11f) {
            const float ft = fAge / 0.11f;
            const float decay = (1.0f - ft) * (1.0f - ft);
            if (fc.selFlash) {
                char oBuf[20];
                std::snprintf(oBuf, sizeof(oBuf), "%.2f", std::clamp(decay * 0.45f, 0.0f, 1.0f));
                fc.selFlash->SetProperty("display", "block");
                fc.selFlash->SetProperty("opacity", oBuf);
            }
            if (fc.card) {
                char tfB[40];
                std::snprintf(tfB, sizeof(tfB), "translateY(%.1fdp)", -2.5f * decay);
                fc.card->SetProperty("transform", tfB);
            }
        } else {
            if (fc.selFlash) fc.selFlash->SetProperty("display", "none");
            if (fc.card) fc.card->SetProperty("transform", "none");
            wselFlashIdx_ = -1;
        }
    }

    char lxBuf[24], tyBuf[24], opBuf[24], tfBuf[64];
    std::snprintf(lxBuf, sizeof(lxBuf), "%.2f%%", GetWpnSelXPercent());
    std::snprintf(tyBuf, sizeof(tyBuf), "%.2f%%", GetWpnSelYPercent());
    std::snprintf(opBuf, sizeof(opBuf), "%.2f", ws.GetAlpha());
    std::snprintf(tfBuf, sizeof(tfBuf), "translateY(%.1fdp) scale(%.2f)", ws.GetSlideY(), GetWpnSelScale());
    SetPropCached(wselRootEl_, "wsel.l", "left", lxBuf);
    SetPropCached(wselRootEl_, "wsel.t", "top", tyBuf);
    SetPropCached(wselRootEl_, "wsel.o", "opacity", opBuf);
    SetPropCached(wselRootEl_, "wsel.tf", "transform", tfBuf);
}

void UiHost::UpdateTextMenuMouse(int uiWidth, int uiHeight) {
    const double now = GetHudState().elapsedTime;
    const bool altHeld = ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0);
    const bool hasCustomMenu = IsTextMenuEnabled() && SystemUiRouter::Instance().IsMenuDisplayed();
    const bool hasCustomVote = IsVoteEnabled() && SystemUiRouter::Instance().IsVoteDisplayed();
    const bool menuOrGrace = hasCustomMenu || hasCustomVote ||
                             (tmenuMouseActive_ && now < tmenuReleaseGraceUntil_);
    const bool wantMouse = IsPluginEnabled() &&
                           menuOrGrace &&
                           !ConfigMenu::Instance().IsOpen() &&
                           !IsChatInputOpen() && altHeld;

    if (!wantMouse) {
        ReleaseTextMenuMouse();
        return;
    }

    HWND hwnd = WindowFromDC(wglGetCurrentDC());
    if (!hwnd) hwnd = GetActiveWindow();

    if (!tmenuMouseActive_) {
        tmenuMouseActive_ = true;
        tmenuMouseDown_ = false;
        tmenuHoverSlot_ = 0;
        if (g_exportfuncs.IN_ClearStates) g_exportfuncs.IN_ClearStates();
        TmSdlDrainRelativeMotion();
        tmenuWasSdlRelative_ = TmSdlGetRelativeMouseMode();
        if (g_exportfuncs.IN_DeactivateMouse) g_exportfuncs.IN_DeactivateMouse();
        if (g_engfuncs.pfnSetMouseEnable) g_engfuncs.pfnSetMouseEnable(0);
        TmSdlSetRelativeMouseMode(0);
        TmSdlShowCursor(0);
        ClipCursor(nullptr);
        if (auto* surf = TmGetVguiSurface()) surf->UnlockCursor();
        // Do NOT call SetCursorPos() here — keep the cursor naturally where it is instead of warping!
    }

    if (TmSdlGetRelativeMouseMode() != 0) {
        TmSdlSetRelativeMouseMode(0);
        TmSdlShowCursor(0);
    }

    if (hwnd) {
        POINT pt{};
        if (GetCursorPos(&pt) && ScreenToClient(hwnd, &pt)) {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            int cw = (std::max)(1, static_cast<int>(rc.right - rc.left));
            int ch = (std::max)(1, static_cast<int>(rc.bottom - rc.top));
            tmenuMouseX_ = std::clamp(static_cast<int>(static_cast<float>(pt.x) * uiWidth / cw), 0, uiWidth - 1);
            tmenuMouseY_ = std::clamp(static_cast<int>(static_cast<float>(pt.y) * uiHeight / ch), 0, uiHeight - 1);
        }
    }

    if (!overlayDoc_) return;

    if (Rml::Element* cur = overlayDoc_->GetElementById("tmenu-cursor")) {
        cur->SetClass("hidden", false);
        char xb[24], yb[24];
        std::snprintf(xb, sizeof(xb), "%dpx", tmenuMouseX_);
        std::snprintf(yb, sizeof(yb), "%dpx", tmenuMouseY_);
        SetPropCached(cur, "tcur.l", "left", xb);
        SetPropCached(cur, "tcur.t", "top", yb);
    }

    // Hit-test selectable CTextMenu rows in-place:
    // MUST call row->Project(pt) before IsPointWithinElement(pt) to invert scale(1.2x) + 3D perspective/rotateY!
    int foundSlot = 0;
    const Rml::Vector2f mousePt(static_cast<float>(tmenuMouseX_), static_cast<float>(tmenuMouseY_));
    for (int s = 1; s <= 10; ++s) {
        if (Rml::Element* row = overlayDoc_->GetElementById("tmenu-slot-" + std::to_string(s))) {
            Rml::Vector2f pt = mousePt;
            if (row->Project(pt) && row->IsPointWithinElement(pt)) {
                foundSlot = s;
                break;
            }
        }
    }

    if (foundSlot != tmenuHoverSlot_) {
        if (tmenuHoverSlot_ > 0) {
            if (Rml::Element* prev = overlayDoc_->GetElementById("tmenu-slot-" + std::to_string(tmenuHoverSlot_))) {
                prev->SetClass("hover", false);
            }
        }
        if (foundSlot > 0) {
            if (Rml::Element* cur = overlayDoc_->GetElementById("tmenu-slot-" + std::to_string(foundSlot))) {
                cur->SetClass("hover", true);
            }
        }
        tmenuHoverSlot_ = foundSlot;
    }

    // Hit-test Division 2 Squad Vote Card Yes/No buttons in-place (with full transform projection)
    int foundVote = 0;
    if (hasCustomVote) {
        if (Rml::Element* yBtn = overlayDoc_->GetElementById("vote-btn-yes")) {
            Rml::Vector2f pt = mousePt;
            if (yBtn->Project(pt) && yBtn->IsPointWithinElement(pt)) foundVote = 1;
        }
        if (foundVote == 0) {
            if (Rml::Element* nBtn = overlayDoc_->GetElementById("vote-btn-no")) {
                Rml::Vector2f pt = mousePt;
                if (nBtn->Project(pt) && nBtn->IsPointWithinElement(pt)) foundVote = 2;
            }
        }
    }
    if (foundVote != voteHoverBtn_) {
        if (voteHoverBtn_ > 0) {
            const char* pid = (voteHoverBtn_ == 1) ? "vote-btn-yes" : "vote-btn-no";
            if (Rml::Element* prev = overlayDoc_->GetElementById(pid)) prev->SetClass("hover", false);
        }
        if (foundVote > 0) {
            const char* cid = (foundVote == 1) ? "vote-btn-yes" : "vote-btn-no";
            if (Rml::Element* cur = overlayDoc_->GetElementById(cid)) cur->SetClass("hover", true);
        }
        voteHoverBtn_ = foundVote;
    }

    // Hit-test Division 2 Chatbox channel tabs & chrome buttons when expanded
    int foundChatTab = -1;
    int foundChatBtn = 0;
    if (IsChatEnabled()) {
        for (int t = 0; t < 3; ++t) {
            if (Rml::Element* tabEl = overlayDoc_->GetElementById("chat-tab-" + std::to_string(t))) {
                Rml::Vector2f pt = mousePt;
                if (tabEl->Project(pt) && tabEl->IsPointWithinElement(pt)) {
                    foundChatTab = t;
                    break;
                }
            }
        }
        if (foundChatTab < 0) {
            auto hitEl = [&](const char* id) -> bool {
                if (Rml::Element* el = overlayDoc_->GetElementById(id)) {
                    Rml::Vector2f pt = mousePt;
                    return el->Project(pt) && el->IsPointWithinElement(pt);
                }
                return false;
            };
            if (hitEl("chat-btn-min") || hitEl("chat-btn-close")) foundChatBtn = 1;
            else if (hitEl("chat-btn-send")) foundChatBtn = 2;
        }
    }
    if (foundChatTab != chatHoverTab_) {
        if (chatHoverTab_ >= 0) {
            if (Rml::Element* prev = overlayDoc_->GetElementById("chat-tab-" + std::to_string(chatHoverTab_))) {
                prev->SetClass("hover", false);
            }
        }
        if (foundChatTab >= 0) {
            if (Rml::Element* cur = overlayDoc_->GetElementById("chat-tab-" + std::to_string(foundChatTab))) {
                cur->SetClass("hover", true);
            }
        }
        chatHoverTab_ = foundChatTab;
    }
    if (foundChatBtn != chatHoverBtn_) {
        auto setBtnHover = [&](int btn, bool on) {
            if (btn == 1) {
                if (Rml::Element* e = overlayDoc_->GetElementById("chat-btn-min")) e->SetClass("hover", on);
                if (Rml::Element* e = overlayDoc_->GetElementById("chat-btn-close")) e->SetClass("hover", on);
            } else if (btn == 2) {
                if (Rml::Element* e = overlayDoc_->GetElementById("chat-btn-send")) e->SetClass("hover", on);
            }
        };
        if (chatHoverBtn_ > 0) setBtnHover(chatHoverBtn_, false);
        if (foundChatBtn > 0) setBtnHover(foundChatBtn, true);
        chatHoverBtn_ = foundChatBtn;
    }
}

void UiHost::EnsureChatWheelHook(HWND hwnd) {
    if (!hwnd || (g_chatWheelHwnd == hwnd && g_chatWheelOrigProc)) {
        return;
    }
    UnhookChatWheel();
    const bool isUni = (IsWindowUnicode(hwnd) != FALSE);
    WNDPROC orig = isUni
                       ? reinterpret_cast<WNDPROC>(SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(ChatWheelWndProc)))
                       : reinterpret_cast<WNDPROC>(SetWindowLongPtrA(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(ChatWheelWndProc)));
    if (orig && orig != ChatWheelWndProc) {
        g_chatWheelHwnd = hwnd;
        g_chatWheelOrigProc = orig;
        g_chatWheelIsUnicode = isUni;
    }
}

void UiHost::UnhookChatWheel() {
    if (g_chatWheelHwnd && g_chatWheelOrigProc && IsWindow(g_chatWheelHwnd)) {
        LONG_PTR cur = g_chatWheelIsUnicode
                           ? GetWindowLongPtrW(g_chatWheelHwnd, GWLP_WNDPROC)
                           : GetWindowLongPtrA(g_chatWheelHwnd, GWLP_WNDPROC);
        if (cur == reinterpret_cast<LONG_PTR>(ChatWheelWndProc)) {
            if (g_chatWheelIsUnicode) {
                SetWindowLongPtrW(g_chatWheelHwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_chatWheelOrigProc));
            } else {
                SetWindowLongPtrA(g_chatWheelHwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_chatWheelOrigProc));
            }
        }
    }
    g_chatWheelHwnd = nullptr;
    g_chatWheelOrigProc = nullptr;
    g_chatWheelIsUnicode = false;
}

void UiHost::ClearChatSelection() {
    chatSelecting_ = false;
    chatSelAnchorId_ = 0;
    chatSelAnchorCp_ = 0;
    chatSelFocusId_ = 0;
    chatSelFocusCp_ = 0;
}

void UiHost::CloseChatContextMenu() {
    chatCtxEntryId_ = 0;
    chatHoverCtxId_.clear();
}

bool UiHost::HasChatSelection() const {
    if (chatSelAnchorId_ == 0 || chatSelFocusId_ == 0) return false;
    return (chatSelAnchorId_ != chatSelFocusId_) || (chatSelAnchorCp_ != chatSelFocusCp_);
}

void UiHost::NotifyChatCopied(const std::string& label) {
    chatCopyToastText_ = label;
    chatCopyToastUntil_ = GetHudState().elapsedTime + 1.85;
}

std::string UiHost::ExtractSelectedChatText() const {
    if (!HasChatSelection()) return {};
    uint64_t selAId = chatSelAnchorId_;
    int selACp = chatSelAnchorCp_;
    uint64_t selBId = chatSelFocusId_;
    int selBCp = chatSelFocusCp_;
    if (selAId > selBId || (selAId == selBId && selACp > selBCp)) {
        std::swap(selAId, selBId);
        std::swap(selACp, selBCp);
    }

    auto extractLineSlice = [](const ChatVisLine& vl, int aCp, int bCp) -> std::string {
        const int totalCp = (vl.cpByteOffsets.size() >= 2) ? static_cast<int>(vl.cpByteOffsets.size()) - 1 : 0;
        const int s0 = std::clamp(aCp, 0, totalCp);
        const int s1 = std::clamp(bCp, 0, totalCp);
        if (s0 >= s1) return {};
        std::string out;
        bool prevHadSpace = false;
        for (const auto& seg : vl.segments) {
            const int hiA = (std::max)(seg.cpStart, s0);
            const int hiB = (std::min)(seg.cpEnd, s1);
            if (hiA < hiB) {
                if (!out.empty() && prevHadSpace) {
                    out += ' ';
                }
                out += SliceUtf8ByCp(vl.fullText, vl.cpByteOffsets, hiA, hiB);
                prevHadSpace = seg.spaceAfter;
            }
        }
        return out;
    };

    const auto& sysUi = SystemUiRouter::Instance();
    const int activeTab = sysUi.GetChatTab();
    std::string result;
    for (const auto& e : sysUi.GetChatLog()) {
        if (activeTab == 1 && e.category != ChatCategory::Player) continue;
        if (activeTab == 2 && e.category != ChatCategory::System) continue;
        if (e.id < selAId || e.id > selBId) continue;

        const ChatVisLine* vis = nullptr;
        for (const auto& vl : chatVisLines_) {
            if (vl.entryId == e.id) {
                vis = &vl;
                break;
            }
        }

        std::string piece;
        if (vis) {
            const int totalCp = (vis->cpByteOffsets.size() >= 2) ? static_cast<int>(vis->cpByteOffsets.size()) - 1 : 0;
            const int aCp = (e.id == selAId) ? selACp : 0;
            const int bCp = (e.id == selBId) ? selBCp : totalCp;
            piece = extractLineSlice(*vis, aCp, bCp);
        } else {
            piece = (e.category == ChatCategory::Player) ? (e.senderName + " > " + e.body) : e.body;
        }
        if (!piece.empty()) {
            if (!result.empty()) result += "\r\n";
            result += piece;
        }
    }
    return result;
}

bool UiHost::HitTestChatLog(float mx, float my, uint64_t& outEntryId, int& outCp, int& outVisIdx) const {
    if (!overlayDoc_ || chatVisLines_.empty()) return false;
    const Rml::Vector2f mousePt(mx, my);
    const int count = static_cast<int>(chatVisLines_.size());

    int chosenIdx = -1;
    Rml::Element* chosenEl = nullptr;
    float chosenLocalX = 0.0f;
    float chosenLocalY = 0.0f;
    Rml::Vector2f chosenSize(100.0f, 16.0f);
    float bestGapDist = 1e9f;

    for (int i = 0; i < count; ++i) {
        Rml::Element* lineEl = overlayDoc_->GetElementById("chat-line-" + std::to_string(i));
        if (!lineEl) continue;
        Rml::Vector2f p = mousePt;
        if (!lineEl->Project(p)) continue;
        const Rml::Vector2f origin = lineEl->GetAbsoluteOffset(Rml::BoxArea::Content);
        const Rml::Vector2f size = lineEl->GetBox().GetSize(Rml::BoxArea::Content);
        const float lx = p.x - origin.x;
        const float ly = p.y - origin.y;

        if (i == 0 && ly < 0.0f) {
            outEntryId = chatVisLines_[0].entryId;
            outCp = 0;
            outVisIdx = 0;
            return true;
        }
        if (ly >= 0.0f && ly <= size.y) {
            chosenIdx = i;
            chosenEl = lineEl;
            chosenLocalX = lx;
            chosenLocalY = ly;
            chosenSize = size;
            break;
        }
        float gapDist = (ly < 0.0f) ? -ly : (ly - size.y);
        if (gapDist < bestGapDist) {
            bestGapDist = gapDist;
            chosenIdx = i;
            chosenEl = lineEl;
            chosenLocalX = lx;
            chosenLocalY = std::clamp(ly, 0.0f, (std::max)(0.0f, size.y - 0.5f));
            chosenSize = size;
        }
        if (i == count - 1 && ly > size.y) {
            const auto& lastVl = chatVisLines_.back();
            outEntryId = lastVl.entryId;
            outCp = (lastVl.cpByteOffsets.size() >= 2) ? static_cast<int>(lastVl.cpByteOffsets.size()) - 1 : 0;
            outVisIdx = count - 1;
            return true;
        }
    }

    if (chosenIdx < 0 || !chosenEl) return false;
    const auto& vl = chatVisLines_[static_cast<size_t>(chosenIdx)];
    const int totalCp = (vl.cpByteOffsets.size() >= 2) ? static_cast<int>(vl.cpByteOffsets.size()) - 1 : 0;
    outEntryId = vl.entryId;
    outVisIdx = chosenIdx;
    if (totalCp <= 0) {
        outCp = 0;
        return true;
    }

    Rml::FontEngineInterface* fontEng = Rml::GetFontEngineInterface();
    Rml::FontFaceHandle regFont = chosenEl->GetFontFaceHandle();
    if (!fontEng || !regFont) {
        outCp = (chosenLocalX <= 0.0f) ? 0 : totalCp;
        return true;
    }

    Rml::FontFaceHandle boldFont = regFont;
    for (int c = 0; c < chosenEl->GetNumChildren(); ++c) {
        if (Rml::Element* ch = chosenEl->GetChild(c)) {
            if (ch->IsClassSet("chat-name") || ch->IsClassSet("chat-chan") || ch->IsClassSet("chat-sep")) {
                if (Rml::FontFaceHandle bf = ch->GetFontFaceHandle()) {
                    boldFont = bf;
                    break;
                }
            }
        }
    }

    const float maxW = (std::max)(16.0f, chosenSize.x);
    const float rowH = (std::max)(8.0f, chosenEl->GetLineHeight());
    const int numSubRows = (std::max)(1, static_cast<int>(std::lround(chosenSize.y / rowH)));
    const int targetSubRow = std::clamp(static_cast<int>(std::floor((std::max)(0.0f, chosenLocalY) / rowH)), 0, numSubRows - 1);
    const float dpRatio = context_ ? context_->GetDensityIndependentPixelRatio() : 1.0f;
    const Rml::String emptyLang;
    const Rml::TextShapingContext shapingCtx{emptyLang};

    int curRow = 0;
    float curX = 0.0f;
    int bestCp = 0;

    for (const auto& seg : vl.segments) {
        if (seg.leadingInlineDp > 0.0f) {
            const float leadPx = seg.leadingInlineDp * dpRatio;
            if (curX > 0.0f && curX + leadPx > maxW + 0.5f) {
                if (curRow == targetSubRow) {
                    outCp = seg.cpStart;
                    return true;
                }
                ++curRow;
                curX = 0.0f;
            }
            curX += leadPx;
        }
        Rml::FontFaceHandle fh = seg.bold ? boldFont : regFont;
        Rml::Character prior = Rml::Character::Null;
        for (int cp = seg.cpStart; cp < seg.cpEnd; ++cp) {
            const size_t b0 = vl.cpByteOffsets[static_cast<size_t>(cp)];
            const size_t b1 = vl.cpByteOffsets[static_cast<size_t>(cp + 1)];
            const size_t blen = b1 - b0;
            const float chW = static_cast<float>(fontEng->GetStringWidth(
                fh, Rml::StringView(vl.fullText.data() + b0, vl.fullText.data() + b1), shapingCtx, prior));

            if (curX > 0.0f && curX + chW > maxW + 0.5f) {
                if (curRow == targetSubRow) {
                    outCp = cp;
                    return true;
                }
                ++curRow;
                curX = 0.0f;
                prior = Rml::Character::Null;
            }

            if (curRow == targetSubRow) {
                if (chosenLocalX < curX + chW * 0.5f) {
                    outCp = cp;
                    return true;
                }
                bestCp = cp + 1;
            } else if (curRow > targetSubRow) {
                outCp = bestCp;
                return true;
            }

            curX += chW;
            prior = (blen == 1) ? static_cast<Rml::Character>(static_cast<unsigned char>(vl.fullText[b0]))
                                : Rml::Character::Null;
        }
        curX += seg.marginRightDp * dpRatio;
    }

    outCp = (curRow < targetSubRow) ? totalCp : ((curRow == targetSubRow) ? totalCp : bestCp);
    return true;
}

void UiHost::SelectChatWordAt(int visIdx, int cp) {
    if (visIdx < 0 || visIdx >= static_cast<int>(chatVisLines_.size())) return;
    const auto& vl = chatVisLines_[static_cast<size_t>(visIdx)];
    const int totalCp = (vl.cpByteOffsets.size() >= 2) ? static_cast<int>(vl.cpByteOffsets.size()) - 1 : 0;
    if (totalCp <= 0) return;

    int anchor = std::clamp(cp, 0, totalCp - 1);
    auto charClass = [&](int idx) -> int {
        const size_t b0 = vl.cpByteOffsets[static_cast<size_t>(idx)];
        const size_t b1 = vl.cpByteOffsets[static_cast<size_t>(idx + 1)];
        return ClassifyWordChar(vl.fullText, b0, b1 - b0);
    };
    const int cls = charClass(anchor);
    int left = anchor;
    int right = anchor + 1;
    while (left > 0 && charClass(left - 1) == cls) --left;
    while (right < totalCp && charClass(right) == cls) ++right;

    chatSelAnchorId_ = vl.entryId;
    chatSelAnchorCp_ = left;
    chatSelFocusId_ = vl.entryId;
    chatSelFocusCp_ = right;
}

void UiHost::SelectChatLineAt(int visIdx) {
    if (visIdx < 0 || visIdx >= static_cast<int>(chatVisLines_.size())) return;
    const auto& vl = chatVisLines_[static_cast<size_t>(visIdx)];
    const int totalCp = (vl.cpByteOffsets.size() >= 2) ? static_cast<int>(vl.cpByteOffsets.size()) - 1 : 0;
    chatSelAnchorId_ = vl.entryId;
    chatSelAnchorCp_ = 0;
    chatSelFocusId_ = vl.entryId;
    chatSelFocusCp_ = totalCp;
}

bool UiHost::HandleChatWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (!overlayDoc_ || tmenuMouseActive_) return false;

    if (msg == WM_MOUSEWHEEL) {
        CloseChatContextMenu();
        const short zDelta = GET_WHEEL_DELTA_WPARAM(wParam);
        if (zDelta != 0) {
            SystemUiRouter::Instance().ScrollChat(zDelta > 0 ? 2 : -2);
        }
        return true;
    }

    if (msg == WM_KEYDOWN) {
        if (wParam == 'C' && (GetKeyState(VK_CONTROL) & 0x8000) != 0 && HasChatSelection()) {
            std::string sel = ExtractSelectedChatText();
            if (!sel.empty() && ScoreboardTracker::Instance().CopyToClipboardUtf8(sel)) {
                NotifyChatCopied(TrStr("chat.copied_sel", "\xE5\xB7\xB2\xE5\xA4\x8D\xE5\x88\xB6\xE9\x80\x89\xE4\xB8\xAD\xE6\x96\x87\xE6\x9C\xAC"));
            }
            return true;
        }
        if (wParam == VK_ESCAPE && chatCtxEntryId_ != 0) {
            CloseChatContextMenu();
            return true;
        }
        return false;
    }

    if (msg == WM_CHAR) {
        // Swallow Ctrl+C ETX (0x03) while chat log has active selection so VGUI2 input ignores it
        if (wParam == 3 && HasChatSelection()) {
            return true;
        }
        return false;
    }

    const bool isMouseMsg = (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK || msg == WM_MOUSEMOVE ||
                             msg == WM_LBUTTONUP || msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP);
    if (!isMouseMsg) return false;

    RECT rc{};
    if (!GetClientRect(hwnd, &rc)) return false;
    const int cw = (std::max)(1, static_cast<int>(rc.right - rc.left));
    const int ch = (std::max)(1, static_cast<int>(rc.bottom - rc.top));
    const int cx = static_cast<int>(static_cast<short>(LOWORD(lParam)));
    const int cy = static_cast<int>(static_cast<short>(HIWORD(lParam)));
    const float mx = static_cast<float>(std::clamp(static_cast<int>(static_cast<float>(cx) * chatLastUiW_ / cw), 0, (std::max)(1, chatLastUiW_ - 1)));
    const float my = static_cast<float>(std::clamp(static_cast<int>(static_cast<float>(cy) * chatLastUiH_ / ch), 0, (std::max)(1, chatLastUiH_ - 1)));
    const Rml::Vector2f mousePt(mx, my);

    auto hitId = [&](const char* id) -> bool {
        if (Rml::Element* el = overlayDoc_->GetElementById(id)) {
            Rml::Vector2f p = mousePt;
            return el->Project(p) && el->IsPointWithinElement(p);
        }
        return false;
    };

    // 1. Handle open right-click context menu first
    if (chatCtxEntryId_ != 0) {
        if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) {
            const ChatVisLine* targetLine = nullptr;
            for (const auto& vl : chatVisLines_) {
                if (vl.entryId == chatCtxEntryId_) {
                    targetLine = &vl;
                    break;
                }
            }
            if (hitId("chat-ctx-copy-sel")) {
                std::string sel = ExtractSelectedChatText();
                if (!sel.empty() && ScoreboardTracker::Instance().CopyToClipboardUtf8(sel)) {
                    NotifyChatCopied(TrStr("chat.copied_sel", "\xE5\xB7\xB2\xE5\xA4\x8D\xE5\x88\xB6\xE9\x80\x89\xE4\xB8\xAD\xE6\x96\x87\xE6\x9C\xAC"));
                }
                CloseChatContextMenu();
                return true;
            }
            if (targetLine && hitId("chat-ctx-copy-line")) {
                if (!targetLine->copyFullText.empty() && ScoreboardTracker::Instance().CopyToClipboardUtf8(targetLine->copyFullText)) {
                    NotifyChatCopied(TrStr("chat.copied_line", "\xE5\xB7\xB2\xE5\xA4\x8D\xE5\x88\xB6\xE6\x95\xB4\xE6\x9D\xA1\xE6\xB6\x88\xE6\x81\xAF"));
                }
                CloseChatContextMenu();
                return true;
            }
            if (targetLine && hitId("chat-ctx-copy-body")) {
                if (!targetLine->bodyText.empty() && ScoreboardTracker::Instance().CopyToClipboardUtf8(targetLine->bodyText)) {
                    NotifyChatCopied(TrStr("chat.copied_body", "\xE5\xB7\xB2\xE5\xA4\x8D\xE5\x88\xB6\xE6\xB6\x88\xE6\x81\xAF\xE6\xAD\xA3\xE6\x96\x87"));
                }
                CloseChatContextMenu();
                return true;
            }
            if (targetLine && hitId("chat-ctx-copy-name")) {
                if (!targetLine->senderName.empty() && ScoreboardTracker::Instance().CopyToClipboardUtf8(targetLine->senderName)) {
                    NotifyChatCopied(TrStr("chat.copied_name", "\xE5\xB7\xB2\xE5\xA4\x8D\xE5\x88\xB6\xE7\x8E\xA9\xE5\xAE\xB6\xE5\x90\x8D"));
                }
                CloseChatContextMenu();
                return true;
            }
            if (targetLine && !targetLine->extractedLink.empty() && hitId("chat-ctx-copy-link")) {
                if (ScoreboardTracker::Instance().CopyToClipboardUtf8(targetLine->extractedLink)) {
                    NotifyChatCopied(targetLine->extractedIsSteamId
                                         ? TrStr("chat.copied_steamid", "\xE5\xB7\xB2\xE5\xA4\x8D\xE5\x88\xB6 SteamID")
                                         : TrStr("chat.copied_link", "\xE5\xB7\xB2\xE5\xA4\x8D\xE5\x88\xB6\xE9\x93\xBE\xE6\x8E\xA5"));
                }
                CloseChatContextMenu();
                return true;
            }
            if (hitId("chat-ctx-menu")) {
                return true;
            }
            CloseChatContextMenu();
            // Fall through so clicking a chat line or tab works immediately
        } else if ((msg == WM_LBUTTONUP || msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP) && hitId("chat-ctx-menu")) {
            return true;
        }
    }

    // 2. Left click: tabs, send button, or drag-select inside chat log
    if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) {
        for (int t = 0; t < 3; ++t) {
            std::string tid = "chat-tab-" + std::to_string(t);
            if (hitId(tid.c_str())) {
                SystemUiRouter::Instance().SetChatTab(t);
                ClearChatSelection();
                CloseChatContextMenu();
                return true;
            }
        }
        if (hitId("chat-btn-send")) {
            PostMessageA(hwnd, WM_KEYDOWN, VK_RETURN, 0);
            PostMessageA(hwnd, WM_KEYUP, VK_RETURN, 0);
            return true;
        }
        if (hitId("chat-log-frame")) {
            uint64_t eid = 0;
            int cp = 0;
            int visIdx = -1;
            if (HitTestChatLog(mx, my, eid, cp, visIdx)) {
                const uint64_t nowTick = GetTickCount64();
                const bool within = (nowTick - chatLastClickTick_ <= 420) &&
                                    (std::abs(cx - chatLastClickX_) <= 6) &&
                                    (std::abs(cy - chatLastClickY_) <= 6);
                chatClickStreak_ = within ? ((chatClickStreak_ % 3) + 1) : 1;
                chatLastClickTick_ = nowTick;
                chatLastClickX_ = cx;
                chatLastClickY_ = cy;

                if (chatClickStreak_ == 1) {
                    chatSelAnchorId_ = eid;
                    chatSelAnchorCp_ = cp;
                    chatSelFocusId_ = eid;
                    chatSelFocusCp_ = cp;
                    chatSelecting_ = true;
                } else if (chatClickStreak_ == 2) {
                    SelectChatWordAt(visIdx, cp);
                    chatSelecting_ = false;
                } else {
                    SelectChatLineAt(visIdx);
                    chatSelecting_ = false;
                }
            }
            return true; // Swallow click inside chat log so VGUI2 input retains typing focus
        }
        // Click outside chat log (e.g., #chat-input-slot) clears log selection and passes through normally
        ClearChatSelection();
        return false;
    }

    if (msg == WM_MOUSEMOVE) {
        if (chatSelecting_) {
            uint64_t eid = 0;
            int cp = 0;
            int visIdx = -1;
            if (HitTestChatLog(mx, my, eid, cp, visIdx)) {
                chatSelFocusId_ = eid;
                chatSelFocusCp_ = cp;
            }
            return true;
        }
        return false;
    }

    if (msg == WM_LBUTTONUP) {
        if (chatSelecting_) {
            uint64_t eid = 0;
            int cp = 0;
            int visIdx = -1;
            if (HitTestChatLog(mx, my, eid, cp, visIdx)) {
                chatSelFocusId_ = eid;
                chatSelFocusCp_ = cp;
            }
            chatSelecting_ = false;
            return true;
        }
        return false;
    }

    // 3. Right click on a chat line -> open tactical copy context menu
    if (msg == WM_RBUTTONDOWN) {
        if (hitId("chat-log-frame")) {
            chatSelecting_ = false;
            uint64_t eid = 0;
            int cp = 0;
            int visIdx = -1;
            if (HitTestChatLog(mx, my, eid, cp, visIdx) && visIdx >= 0) {
                chatCtxEntryId_ = eid;
                chatCtxOpenAt_ = GetHudState().elapsedTime;
                chatCtxX_ = static_cast<int>(mx) + 4;
                chatCtxY_ = static_cast<int>(my) - 4;
            }
            return true;
        }
        if (chatCtxEntryId_ != 0) {
            CloseChatContextMenu();
        }
        return false;
    }

    if (msg == WM_RBUTTONUP) {
        if (chatCtxEntryId_ != 0 || hitId("chat-log-frame")) {
            return true;
        }
        return false;
    }

    return false;
}

void UiHost::UpdateChatDirectMouse(int uiWidth, int uiHeight) {
    chatLastUiW_ = (std::max)(1, uiWidth);
    chatLastUiH_ = (std::max)(1, uiHeight);

    // When typing inside CaptionMod's VGUI2 ChatInputLine, the OS cursor is already unlocked!
    // Maintain hover highlights and ensure ChatWheelWndProc hook is active while chat is open.
    if (!overlayDoc_ || !IsChatEnabled() || !IsChatInputOpen() || ConfigMenu::Instance().IsOpen() || tmenuMouseActive_) {
        chatDirectLmbPrev_ = false;
        if (chatSelecting_ || chatSelAnchorId_ != 0 || chatSelFocusId_ != 0) {
            ClearChatSelection();
        }
        if (chatCtxEntryId_ != 0) {
            CloseChatContextMenu();
        }
        if (chatHoverLineIdx_ >= 0 && overlayDoc_) {
            if (Rml::Element* prev = overlayDoc_->GetElementById("chat-line-" + std::to_string(chatHoverLineIdx_))) {
                prev->SetClass("hover-line", false);
            }
            chatHoverLineIdx_ = -1;
        }
        return;
    }
    HWND hwnd = WindowFromDC(wglGetCurrentDC());
    if (!hwnd) hwnd = GetActiveWindow();
    if (!hwnd) return;
    EnsureChatWheelHook(hwnd);

    // Safety release if LMB was released outside the game window
    if (chatSelecting_ && (GetAsyncKeyState(VK_LBUTTON) & 0x8000) == 0) {
        chatSelecting_ = false;
    }

    POINT pt{};
    if (!GetCursorPos(&pt) || !ScreenToClient(hwnd, &pt)) return;
    RECT rc{};
    GetClientRect(hwnd, &rc);
    int cw = (std::max)(1, static_cast<int>(rc.right - rc.left));
    int ch = (std::max)(1, static_cast<int>(rc.bottom - rc.top));
    int mx = std::clamp(static_cast<int>(static_cast<float>(pt.x) * uiWidth / cw), 0, uiWidth - 1);
    int my = std::clamp(static_cast<int>(static_cast<float>(pt.y) * uiHeight / ch), 0, uiHeight - 1);
    const Rml::Vector2f mousePt(static_cast<float>(mx), static_cast<float>(my));

    // Context menu button hover state
    std::string foundCtx;
    if (chatCtxEntryId_ != 0) {
        static constexpr const char* kChatCtxIds[] = {
            "chat-ctx-copy-sel", "chat-ctx-copy-line", "chat-ctx-copy-body",
            "chat-ctx-copy-name", "chat-ctx-copy-link"
        };
        for (const char* cid : kChatCtxIds) {
            if (Rml::Element* el = overlayDoc_->GetElementById(cid)) {
                Rml::Vector2f p = mousePt;
                if (el->Project(p) && el->IsPointWithinElement(p)) {
                    foundCtx = cid;
                    break;
                }
            }
        }
    }
    if (foundCtx != chatHoverCtxId_) {
        if (!chatHoverCtxId_.empty()) {
            if (Rml::Element* prev = overlayDoc_->GetElementById(chatHoverCtxId_)) prev->SetClass("hover", false);
        }
        if (!foundCtx.empty()) {
            if (Rml::Element* cur = overlayDoc_->GetElementById(foundCtx)) cur->SetClass("hover", true);
        }
        chatHoverCtxId_ = std::move(foundCtx);
    }

    // Subtle line hover highlight when cursor moves over chat log (with context menu closed)
    int foundLine = -1;
    if (chatCtxEntryId_ == 0 && !chatVisLines_.empty()) {
        for (int i = 0; i < static_cast<int>(chatVisLines_.size()); ++i) {
            if (Rml::Element* lineEl = overlayDoc_->GetElementById("chat-line-" + std::to_string(i))) {
                Rml::Vector2f p = mousePt;
                if (lineEl->Project(p) && lineEl->IsPointWithinElement(p)) {
                    foundLine = i;
                    break;
                }
            }
        }
    }
    if (foundLine != chatHoverLineIdx_) {
        if (chatHoverLineIdx_ >= 0) {
            if (Rml::Element* prev = overlayDoc_->GetElementById("chat-line-" + std::to_string(chatHoverLineIdx_))) {
                prev->SetClass("hover-line", false);
            }
        }
        if (foundLine >= 0) {
            if (Rml::Element* cur = overlayDoc_->GetElementById("chat-line-" + std::to_string(foundLine))) {
                cur->SetClass("hover-line", true);
            }
        }
        chatHoverLineIdx_ = foundLine;
    } else if (foundLine >= 0) {
        // Re-assert class in case SetInnerRML rebuilt chat DOM this frame
        if (Rml::Element* cur = overlayDoc_->GetElementById("chat-line-" + std::to_string(foundLine))) {
            cur->SetClass("hover-line", true);
        }
    }

    int foundTab = -1;
    int foundBtn = 0;
    if (chatCtxEntryId_ == 0) {
        for (int t = 0; t < 3; ++t) {
            if (Rml::Element* tabEl = overlayDoc_->GetElementById("chat-tab-" + std::to_string(t))) {
                Rml::Vector2f p = mousePt;
                if (tabEl->Project(p) && tabEl->IsPointWithinElement(p)) {
                    foundTab = t;
                    break;
                }
            }
        }
        if (foundTab < 0) {
            if (Rml::Element* el = overlayDoc_->GetElementById("chat-btn-send")) {
                Rml::Vector2f p = mousePt;
                if (el->Project(p) && el->IsPointWithinElement(p)) foundBtn = 2;
            }
        }
    }
    if (foundTab != chatHoverTab_) {
        if (chatHoverTab_ >= 0) {
            if (Rml::Element* prev = overlayDoc_->GetElementById("chat-tab-" + std::to_string(chatHoverTab_))) {
                prev->SetClass("hover", false);
            }
        }
        if (foundTab >= 0) {
            if (Rml::Element* cur = overlayDoc_->GetElementById("chat-tab-" + std::to_string(foundTab))) {
                cur->SetClass("hover", true);
            }
        }
        chatHoverTab_ = foundTab;
    }
    if (foundBtn != chatHoverBtn_) {
        auto setBtnHover = [&](int btn, bool on) {
            if (btn == 1) {
                if (Rml::Element* e = overlayDoc_->GetElementById("chat-btn-min")) e->SetClass("hover", on);
                if (Rml::Element* e = overlayDoc_->GetElementById("chat-btn-close")) e->SetClass("hover", on);
            } else if (btn == 2) {
                if (Rml::Element* e = overlayDoc_->GetElementById("chat-btn-send")) e->SetClass("hover", on);
            }
        };
        if (chatHoverBtn_ > 0) setBtnHover(chatHoverBtn_, false);
        if (foundBtn > 0) setBtnHover(foundBtn, true);
        chatHoverBtn_ = foundBtn;
    }
}

void UiHost::CloseScoreboardContext() {
    sbCtxPlayerIdx_ = 0;
    sbHoverCtxId_.clear();
}

void UiHost::ReleaseScoreboardMouse() {
    if (!sbMouseActive_) return;
    sbMouseActive_ = false;
    sbMouseLeftDown_ = false;
    sbMouseRightDown_ = false;
    sbHoverPlayerIdx_ = 0;
    sbHoverCtxId_.clear();
    if (overlayDoc_ && !tmenuMouseActive_) {
        if (Rml::Element* cur = overlayDoc_->GetElementById("tmenu-cursor")) {
            cur->SetClass("hidden", true);
        }
    }
    if (!ConfigMenu::Instance().IsOpen() && !tmenuMouseActive_) {
        TmSdlShowCursor(1);
        if (g_engfuncs.pfnSetMouseEnable) g_engfuncs.pfnSetMouseEnable(1);
        if (sbWasSdlRelative_) TmSdlSetRelativeMouseMode(1);
        if (g_exportfuncs.IN_ActivateMouse) g_exportfuncs.IN_ActivateMouse();
        if (g_exportfuncs.IN_Accumulate) g_exportfuncs.IN_Accumulate();
        if (g_exportfuncs.IN_ClearStates) g_exportfuncs.IN_ClearStates();
        TmSdlDrainRelativeMotion();
    }
}

void UiHost::HandleScoreboardMouseClick(bool rightButton, bool down) {
    if (!sbMouseActive_) return;
    bool& prevDown = rightButton ? sbMouseRightDown_ : sbMouseLeftDown_;
    if (prevDown == down) return;
    prevDown = down;
    if (!down) return;

    auto& sb = ScoreboardTracker::Instance();
    const double now = GetHudState().elapsedTime;

    // 1. Check context menu button click (left click)
    if (!rightButton && sbCtxPlayerIdx_ > 0 && !sbHoverCtxId_.empty()) {
        const auto snap = sb.BuildSnapshot();
        const ScoreboardPlayer* target = nullptr;
        for (const auto& p : snap.players) {
            if (p.index == sbCtxPlayerIdx_) { target = &p; break; }
        }
        if (target) {
            if (sbHoverCtxId_ == "sb-ctx-copy-s2") {
                if (sb.CopyToClipboardUtf8(target->steamId2)) {
                    sb.ShowToast(TrStr("sb.toast.copy_s2", "\xE5\xB7\xB2\xE5\xA4\x8D\xE5\x88\xB6 SteamID") + ": " + target->steamId2, now);
                }
            } else if (sbHoverCtxId_ == "sb-ctx-copy-s64") {
                if (!target->steamId64Str.empty() && sb.CopyToClipboardUtf8(target->steamId64Str)) {
                    sb.ShowToast(TrStr("sb.toast.copy_s64", "\xE5\xB7\xB2\xE5\xA4\x8D\xE5\x88\xB6 SteamID64") + ": " + target->steamId64Str, now);
                }
            } else if (sbHoverCtxId_ == "sb-ctx-profile") {
                if (target->steamId64 != 0 && sb.OpenSteamProfile(target->steamId64)) {
                    sb.ShowToast(TrStr("sb.toast.profile_ok", "\xE5\xB7\xB2\xE6\x89\x93\xE5\xBC\x80 Steam \xE4\xB8\xAA\xE4\xBA\xBA\xE4\xB8\xBB\xE9\xA1\xB5"), now);
                } else {
                    sb.ShowToast(TrStr("sb.toast.profile_fail", "\xE6\x97\xA0\xE6\xB3\x95\xE6\x89\x93\xE5\xBC\x80 Steam \xE4\xB8\xBB\xE9\xA1\xB5 (BOT \xE6\x88\x96\xE6\x9C\xAA\xE7\x99\xBB\xE5\xBD\x95 Steam)"), now);
                }
                CloseScoreboardContext();
            } else if (sbHoverCtxId_ == "sb-ctx-copy-url") {
                if (target->steamId64 != 0) {
                    std::string url = "https://steamcommunity.com/profiles/" + target->steamId64Str;
                    if (sb.CopyToClipboardUtf8(url)) {
                        sb.ShowToast(TrStr("sb.toast.copy_url", "\xE5\xB7\xB2\xE5\xA4\x8D\xE5\x88\xB6\xE4\xB8\xBB\xE9\xA1\xB5\xE9\x93\xBE\xE6\x8E\xA5"), now);
                    }
                }
                CloseScoreboardContext();
            } else if (sbHoverCtxId_ == "sb-ctx-copy-name") {
                if (sb.CopyToClipboardUtf8(target->name)) {
                    sb.ShowToast(TrStr("sb.toast.copy_name", "\xE5\xB7\xB2\xE5\xA4\x8D\xE5\x88\xB6\xE7\x8E\xA9\xE5\xAE\xB6\xE5\x90\x8D") + ": " + target->name, now);
                }
                CloseScoreboardContext();
            } else if (sbHoverCtxId_ == "sb-ctx-mute") {
                if (!target->isSelf && target->steamId64 != 0) {
                    bool muted = sb.ToggleMutePlayer(target->index);
                    sb.ShowToast((muted ? TrStr("sb.toast.muted", "\xE5\xB7\xB2\xE5\xB1\x8F\xE8\x94\xBD\xE8\xAF\xAD\xE9\x9F\xB3")
                                        : TrStr("sb.toast.unmuted", "\xE5\xB7\xB2\xE5\x8F\x96\xE6\xB6\x88\xE5\xB1\x8F\xE8\x94\xBD\xE8\xAF\xAD\xE9\x9F\xB3")) +
                                     ": " + target->name,
                                 now);
                }
            } else if (sbHoverCtxId_ == "sb-ctx-votekick") {
                if (!target->isSelf) {
                    sb.IssueVoteKick(target->index);
                    sb.ShowToast(TrStr("sb.toast.votekick", "\xE5\xB7\xB2\xE5\x8F\x91\xE8\xB5\xB7\xE8\xB8\xA2\xE5\x87\xBA\xE6\x8A\x95\xE7\xA5\xA8") + ": " + target->name, now);
                }
                CloseScoreboardContext();
            }
        }
        return;
    }

    // 2. Click on a player row -> open / move Tactical Dossier context menu
    if (sbHoverPlayerIdx_ > 0) {
        sbCtxPlayerIdx_ = sbHoverPlayerIdx_;
        sbCtxOpenAt_ = GetHudState().elapsedTime;
        const float dpRatio = context_ ? (std::max)(0.5f, context_->GetDensityIndependentPixelRatio()) : 1.0f;
        const int maxX = (std::max)(12, static_cast<int>(static_cast<float>(sbLastUiW_) / dpRatio) - 318);
        const int maxY = (std::max)(12, static_cast<int>(static_cast<float>(sbLastUiH_) / dpRatio) - 295);
        sbCtxX_ = std::clamp(static_cast<int>(static_cast<float>(sbMouseX_) / dpRatio) + 6, 12, maxX);
        sbCtxY_ = std::clamp(static_cast<int>(static_cast<float>(sbMouseY_) / dpRatio) + 6, 12, maxY);
        return;
    }

    // 3. Click outside context menu & rows
    if (sbCtxPlayerIdx_ > 0) {
        CloseScoreboardContext();
    } else if (!rightButton) {
        // Clicking empty backdrop closes pinned pointer scoreboard cleanly
        sb.CloseAll();
        CloseScoreboardContext();
        ReleaseScoreboardMouse();
    }
}

void UiHost::HandleScoreboardMouseState(int mstate) {
    if (!sbMouseActive_) return;
    bool leftDown = (mstate & 1) != 0;
    bool rightDown = (mstate & 2) != 0;
    if (leftDown != sbMouseLeftDown_) HandleScoreboardMouseClick(false, leftDown);
    if (rightDown != sbMouseRightDown_) HandleScoreboardMouseClick(true, rightDown);
}

void UiHost::UpdateScoreboardMouse(int uiWidth, int uiHeight) {
    sbLastUiW_ = uiWidth;
    sbLastUiH_ = uiHeight;
    const bool wantMouse = IsPluginEnabled() &&
                           ScoreboardTracker::Instance().IsPointerMode() &&
                           !ConfigMenu::Instance().IsOpen() &&
                           !IsChatInputOpen();
    if (!wantMouse) {
        ReleaseScoreboardMouse();
        if (!ScoreboardTracker::Instance().IsVisible()) {
            CloseScoreboardContext();
        }
        return;
    }

    HWND hwnd = WindowFromDC(wglGetCurrentDC());
    if (!hwnd) hwnd = GetActiveWindow();

    if (!sbMouseActive_) {
        ReleaseTextMenuMouse();
        sbMouseActive_ = true;
        sbMouseLeftDown_ = false;
        sbMouseRightDown_ = false;
        sbWasSdlRelative_ = TmSdlGetRelativeMouseMode();
        if (g_exportfuncs.IN_DeactivateMouse) g_exportfuncs.IN_DeactivateMouse();
        if (g_engfuncs.pfnSetMouseEnable) g_engfuncs.pfnSetMouseEnable(0);
        if (vgui::ISurface* surf = TmGetVguiSurface()) surf->UnlockCursor();
        TmSdlSetRelativeMouseMode(0);
        TmSdlShowCursor(0);
        if (g_exportfuncs.IN_ClearStates) g_exportfuncs.IN_ClearStates();
        TmSdlDrainRelativeMotion();
    }

    if (hwnd) {
        POINT pt{};
        if (GetCursorPos(&pt) && ScreenToClient(hwnd, &pt)) {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            int cw = (std::max)(1, static_cast<int>(rc.right - rc.left));
            int ch = (std::max)(1, static_cast<int>(rc.bottom - rc.top));
            sbMouseX_ = std::clamp(static_cast<int>(static_cast<float>(pt.x) * uiWidth / cw), 0, uiWidth - 1);
            sbMouseY_ = std::clamp(static_cast<int>(static_cast<float>(pt.y) * uiHeight / ch), 0, uiHeight - 1);
        }
    }

    if (!overlayDoc_) return;

    if (Rml::Element* cur = overlayDoc_->GetElementById("tmenu-cursor")) {
        cur->SetClass("hidden", false);
        cur->SetProperty("left", std::to_string(sbMouseX_) + "px");
        cur->SetProperty("top", std::to_string(sbMouseY_) + "px");
    }

    const Rml::Vector2f mousePt(static_cast<float>(sbMouseX_), static_cast<float>(sbMouseY_));

    // Hit-test context menu items first if open
    std::string foundCtx;
    bool insideCtxBox = false;
    if (sbCtxPlayerIdx_ > 0) {
        if (Rml::Element* ctxBox = overlayDoc_->GetElementById("sb-ctx-menu")) {
            Rml::Vector2f p = mousePt;
            if (ctxBox->Project(p) && ctxBox->IsPointWithinElement(p)) {
                insideCtxBox = true;
                static constexpr const char* kCtxIds[] = {
                    "sb-ctx-copy-s2", "sb-ctx-copy-s64", "sb-ctx-profile",
                    "sb-ctx-copy-url", "sb-ctx-copy-name",
                    "sb-ctx-mute", "sb-ctx-votekick"
                };
                for (const char* cid : kCtxIds) {
                    if (Rml::Element* btn = overlayDoc_->GetElementById(cid)) {
                        Rml::Vector2f bp = mousePt;
                        if (btn->Project(bp) && btn->IsPointWithinElement(bp)) {
                            foundCtx = cid;
                            break;
                        }
                    }
                }
            }
        }
    }
    if (foundCtx != sbHoverCtxId_) {
        if (!sbHoverCtxId_.empty()) {
            if (Rml::Element* prev = overlayDoc_->GetElementById(sbHoverCtxId_)) prev->SetClass("hover", false);
        }
        sbHoverCtxId_ = foundCtx;
    }
    if (!sbHoverCtxId_.empty()) {
        if (Rml::Element* cur = overlayDoc_->GetElementById(sbHoverCtxId_)) cur->SetClass("hover", true);
    }

    int foundRow = 0;
    if (!insideCtxBox) {
        for (int i = 1; i <= 32; ++i) {
            if (Rml::Element* rowEl = overlayDoc_->GetElementById("sb-row-" + std::to_string(i))) {
                Rml::Vector2f p = mousePt;
                if (rowEl->Project(p) && rowEl->IsPointWithinElement(p)) {
                    foundRow = i;
                    break;
                }
            }
        }
    }
    if (foundRow != sbHoverPlayerIdx_) {
        if (sbHoverPlayerIdx_ > 0) {
            if (Rml::Element* prev = overlayDoc_->GetElementById("sb-row-" + std::to_string(sbHoverPlayerIdx_))) {
                prev->SetClass("hover", false);
            }
        }
        sbHoverPlayerIdx_ = foundRow;
    }
    if (sbHoverPlayerIdx_ > 0) {
        if (Rml::Element* cur = overlayDoc_->GetElementById("sb-row-" + std::to_string(sbHoverPlayerIdx_))) {
            cur->SetClass("hover", true);
        }
    }
}

void UiHost::UpdateScoreboardDom() {
    if (!overlayDoc_) return;
    Rml::Element* sbEl = overlayDoc_->GetElementById("scoreboard-slot");
    if (!sbEl) return;

    auto& tracker = ScoreboardTracker::Instance();
    const auto& hs = GetHudState();
    const double now = hs.elapsedTime;
    const float dt = std::clamp(hs.deltaTime, 0.001f, 0.05f);
    const bool wantVisible = IsPluginEnabled() && tracker.IsVisible();
    sbWasVisible_ = wantVisible;

    if (wantVisible) {
        // Crisp 0.17s ease-out boot-in
        sbAnim_ = (std::min)(1.0f, sbAnim_ + dt * 5.9f);
    } else {
        // Snappy 0.12s fade-out on Tab release so gameplay resumes immediately without visual pop
        sbAnim_ = (std::max)(0.0f, sbAnim_ - dt * 8.5f);
    }

    if (!wantVisible && sbAnim_ <= 0.01f) {
        if (!lastScoreboardRml_.empty()) {
            sbEl->SetInnerRML("");
            lastScoreboardRml_.clear();
        }
        SetPropCached(sbEl, "sb.op", "opacity", "0.00");
        return;
    }

    bool domRebuilt = false;
    if (wantVisible) {
        std::string rml;
        const auto snap = tracker.BuildSnapshot();
        const bool showAvatar = IsScoreboardAvatarEnabled();
        const bool showVitals = IsScoreboardVitalsEnabled();
        const bool showLoss = IsScoreboardLossEnabled();
        const int sidMode = GetScoreboardSteamIdMode();
        const int glowColMode = GetAllyGlowColorMode();
        const float sbScale = GetScoreboardScale();

        auto pingCls = [](int p) -> const char* {
            if (p < 75) return "ping-good";
            if (p < 150) return "ping-mid";
            return "ping-bad";
        };

        // Format remaining map time if available
        std::string timeStr = "--:--";
        if (hs.hasTimeEnd) {
            int elapsedSince = static_cast<int>(std::floor((std::max)(0.0, now - hs.timeEndUpdatedAt)));
            int rem = (std::max)(0, hs.timeEndSec - elapsedSince);
            char tbuf[24];
            if (rem >= 3600) {
                std::snprintf(tbuf, sizeof(tbuf), "%d:%02d:%02d", rem / 3600, (rem % 3600) / 60, rem % 60);
            } else {
                std::snprintf(tbuf, sizeof(tbuf), "%02d:%02d", rem / 60, rem % 60);
            }
            timeStr = tbuf;
        }

        // Native FreeType em-unit scaling (ZERO CSS transform: scale() when settled -> razor-sharp glyphs!)
        char scaleSty[48];
        std::snprintf(scaleSty, sizeof(scaleSty), "font-size: %.2fdp;", 16.0f * sbScale);

        rml += "<div class=\"sb-backdrop\"><div id=\"sb-wrap\" class=\"sb-wrap\" style=\"";
        rml += scaleSty;
        rml += "\">";

        // Top Bar (Scheme 2: clean SCOREBOARD title + static orange Division 2 bar-chart badge)
        rml += "<div class=\"sb-topbar\"><div class=\"sb-server-col\">";
        rml += "<div class=\"sb-kicker\"><span class=\"sb-kicker-dm\"></span><span class=\"sb-kicker-txt\">" +
               EscapeRml(Tr("sb.kicker", "SHD // \xE6\x88\x98\xE6\x9C\xAF\xE5\x90\x8D\xE5\x86\x8C")) + "</span></div>";
        rml += "<div class=\"sb-server-name\">" + EscapeRml(snap.serverName) + "</div>";
        rml += "<div class=\"sb-meta-strip\">";
        rml += "<span class=\"sb-meta-k\">" + EscapeRml(Tr("sb.meta.map", "\xE5\x9C\xB0\xE5\x9B\xBE:")) + "</span><span class=\"sb-meta-v\">" + EscapeRml(snap.mapName.empty() ? "unknown" : snap.mapName) + "</span>";
        if (!snap.nextMap.empty()) {
            rml += "<span class=\"sb-meta-sep\">|</span><span class=\"sb-meta-k\">" + EscapeRml(Tr("sb.meta.next", "\xE4\xB8\x8B\xE5\xBC\xA0\xE5\x9B\xBE:")) + "</span><span class=\"sb-meta-v\">" + EscapeRml(snap.nextMap) + "</span>";
        }
        if (hs.hasTimeEnd) {
            rml += "<span class=\"sb-meta-sep\">|</span><span class=\"sb-meta-k\">" + EscapeRml(Tr("sb.meta.time", "\xE5\x89\xA9\xE4\xBD\x99:")) + "</span><span class=\"sb-meta-v\">" + EscapeRml(timeStr) + "</span>";
        }
        rml += "<span class=\"sb-meta-sep\">|</span><span class=\"sb-meta-k\">" + EscapeRml(Tr("sb.meta.agents", "\xE5\x9C\xA8\xE7\xBA\xBF:")) + "</span><span class=\"sb-meta-v\">" +
               std::to_string(snap.totalOnline) + " / " + std::to_string(snap.maxPlayers) + "</span>";
        rml += "</div></div>";

        rml += "<div class=\"sb-right-title\"><span class=\"sb-title-txt\">" +
               EscapeRml(Tr("sb.title", "\xE8\xAE\xA1\xE5\x88\x86\xE6\x9D\xBF")) +
               "</span><div class=\"sb-title-badge\"><img class=\"sb-title-icon\" src=\"../icons/icon_sb_bars.tga\" /></div></div>";
        rml += "</div>"; // .sb-topbar

        // Partition players into team sections
        struct TeamGroup {
            std::string title;
            std::string theme;
            std::string icon;
            std::string tag;
            std::vector<const ScoreboardPlayer*> members;
        };
        std::vector<TeamGroup> groups;
        TeamGroup specs{TrStr("sb.team.spec", "\xE8\xA7\x82\xE6\x88\x98\xE5\xB8\xAD"), "spec", "../icons/icon_spec_eye.tga", TrStr("sb.tag.spec", "\xE8\xA7\x82\xE6\x88\x98"), {}};

        if (snap.isTeamPvp) {
            TeamGroup tBlue{TrStr("sb.team.blue", "\xE8\x93\x9D\xE9\x98\x9F"), "blue", "../icons/icon_shd_phoenix.tga", TrStr("sb.tag.blue", "\xE8\x93\x9D\xE9\x98\x9F"), {}};
            TeamGroup tRed{TrStr("sb.team.red", "\xE7\xBA\xA2\xE9\x98\x9F"), "red", "../icons/icon_rogue_skull.tga", TrStr("sb.tag.rogue", "\xE5\x8F\x9B\xE5\x8F\x98"), {}};
            TeamGroup tYellow{TrStr("sb.team.yellow", "\xE9\xBB\x84\xE9\x98\x9F"), "yellow", "../icons/icon_shd_phoenix.tga", TrStr("sb.tag.yellow", "\xE9\xBB\x84\xE9\x98\x9F"), {}};
            TeamGroup tGreen{TrStr("sb.team.green", "\xE7\xBB\xBF\xE9\x98\x9F"), "green", "../icons/icon_shd_phoenix.tga", TrStr("sb.tag.green", "\xE7\xBB\xBF\xE9\x98\x9F"), {}};
            TeamGroup tOther{TrStr("sb.team.coop", "SHD \xE7\x89\xB9\xE5\xB7\xA5"), "", "../icons/icon_shd_phoenix.tga", TrStr("sb.tag.shd", "\xE7\x89\xB9\xE5\xB7\xA5"), {}};
            for (const auto& p : snap.players) {
                if (p.isSpectator) specs.members.push_back(&p);
                else if (p.team == 16) tBlue.members.push_back(&p);
                else if (p.team == 17) tRed.members.push_back(&p);
                else if (p.team == 18) tYellow.members.push_back(&p);
                else if (p.team == 19) tGreen.members.push_back(&p);
                else tOther.members.push_back(&p);
            }
            if (!tBlue.members.empty()) groups.push_back(std::move(tBlue));
            if (!tRed.members.empty()) groups.push_back(std::move(tRed));
            if (!tYellow.members.empty()) groups.push_back(std::move(tYellow));
            if (!tGreen.members.empty()) groups.push_back(std::move(tGreen));
            if (!tOther.members.empty()) groups.push_back(std::move(tOther));
        } else {
            TeamGroup coop{TrStr("sb.team.coop", "SHD \xE7\x89\xB9\xE5\xB7\xA5"), "", "../icons/icon_shd_phoenix.tga", TrStr("sb.tag.coop", "\xE5\x90\x88\xE4\xBD\x9C"), {}};
            for (const auto& p : snap.players) {
                if (p.isSpectator) specs.members.push_back(&p);
                else coop.members.push_back(&p);
            }
            groups.push_back(std::move(coop));
        }
        if (!specs.members.empty()) {
            groups.push_back(std::move(specs));
        }

        const int maxVisPerGroup = (groups.size() > 1) ? 7 : 12;

        for (size_t gi = 0; gi < groups.size(); ++gi) {
            auto& grp = groups[gi];
            std::sort(grp.members.begin(), grp.members.end(), [](const ScoreboardPlayer* a, const ScoreboardPlayer* b) {
                if (a->frags != b->frags) return a->frags > b->frags;
                if (a->deaths != b->deaths) return a->deaths < b->deaths;
                return a->index < b->index;
            });

            int totalScore = 0, pSum = 0, pCnt = 0;
            for (const auto* p : grp.members) {
                totalScore += p->frags;
                if (!p->isBot && p->ping > 0) { pSum += p->ping; ++pCnt; }
            }
            int gAvgPing = (pCnt > 0) ? (pSum / pCnt) : 0;

            rml += "<div class=\"sb-section\"><div class=\"sb-section-head\"><div class=\"sb-team-title-wrap\">";
            rml += "<span class=\"sb-team-title" + (grp.theme.empty() ? std::string("") : (" " + grp.theme)) + "\">" + EscapeRml(grp.title) + "</span>";
            rml += "<span class=\"sb-team-count\">" + std::to_string(grp.members.size()) + " " + EscapeRml(Tr("sb.sec.count_unit", "\xE5\x90\x8D\xE7\x89\xB9\xE5\xB7\xA5")) + "</span></div>";
            rml += "<div class=\"sb-team-stats\"><span class=\"sb-stat-k\">" + EscapeRml(Tr("sb.sec.score", "\xE6\x80\xBB\xE5\x88\x86")) + "</span><span class=\"sb-stat-v\">" + std::to_string(totalScore) + "</span>";
            rml += "<span class=\"sb-stat-k\">" + EscapeRml(Tr("sb.sec.avg_ping", "\xE5\xB9\xB3\xE5\x9D\x87\xE5\xBB\xB6\xE8\xBF\x9F")) + "</span><span class=\"sb-stat-v\">" + std::to_string(gAvgPing) + " ms</span></div></div>";

            rml += "<div class=\"sb-table\"><img class=\"frosted-bg\" src=\"$backdrop_blur\" /><div class=\"sb-table-inner\">";

            // Table Header
            rml += "<div class=\"sb-thead\">";
            rml += "<div class=\"sb-th col-team\"><span class=\"sb-th-txt\">" + EscapeRml(Tr("sb.col.team", "\xE9\x98\xB5\xE8\x90\xA5")) + "</span></div>";
            rml += "<div class=\"sb-th col-name\"><span class=\"sb-th-txt\">" + EscapeRml(Tr("sb.col.name", "\xE7\x8E\xA9\xE5\xAE\xB6")) + "</span></div>";
            if (sidMode > 0) {
                rml += "<div class=\"sb-th col-sid\"><span class=\"sb-th-txt\">" + EscapeRml(sidMode == 2 ? Tr("sb.col.sid64", "SteamID64") : Tr("sb.col.sid", "SteamID")) + "</span></div>";
            }
            if (showVitals) {
                rml += "<div class=\"sb-th col-vitals\"><span class=\"sb-th-txt\">" + EscapeRml(Tr("sb.col.vitals", "\xE8\xA1\x80\xE9\x87\x8F / \xE6\x8A\xA4\xE7\x94\xB2")) + "</span></div>";
            }
            rml += "<div class=\"sb-th col-score\"><span class=\"sb-th-txt\">" + EscapeRml(Tr("sb.col.score", "\xE5\xBE\x97\xE5\x88\x86")) + "</span></div>";
            rml += "<div class=\"sb-th col-deaths\"><span class=\"sb-th-txt\">" + EscapeRml(Tr("sb.col.deaths", "\xE9\x98\xB5\xE4\xBA\xA1")) + "</span></div>";
            rml += showLoss
                       ? ("<div class=\"sb-th col-ping\"><span class=\"sb-th-txt\">" + EscapeRml(Tr("sb.col.ping", "\xE5\xBB\xB6\xE8\xBF\x9F")) + "</span></div><div class=\"sb-th col-loss last\"><span class=\"sb-th-txt\">" + EscapeRml(Tr("sb.col.loss", "\xE4\xB8\xA2\xE5\x8C\x85")) + "</span></div>")
                       : ("<div class=\"sb-th col-ping last\"><span class=\"sb-th-txt\">" + EscapeRml(Tr("sb.col.ping", "\xE5\xBB\xB6\xE8\xBF\x9F")) + "</span></div>");
            rml += "</div>";

            // Table Split Body
            const bool isSingleRow = (grp.members.size() == 1);
            rml += "<div class=\"sb-tbody-split\">";
            rml += "<div class=\"sb-emblem-col" + (grp.theme.empty() ? std::string("") : (" " + grp.theme)) +
                   std::string(isSingleRow ? " compact-1" : "") + "\">"
                   "<img class=\"sb-emblem-img\" src=\"" + grp.icon + "\" />";
            if (!isSingleRow) {
                rml += "<span class=\"sb-emblem-lbl\">" + EscapeRml(grp.tag) + "</span>";
            }
            rml += "</div>";

            rml += "<div class=\"sb-rows-wrap\">";
            const int totalRows = static_cast<int>(grp.members.size());
            const int maxScroll = (std::max)(0, totalRows - maxVisPerGroup);
            const int scrollOff = (gi == 0) ? std::clamp(tracker.GetScrollRows(), 0, maxScroll) : 0;
            const int endRow = (std::min)(totalRows, scrollOff + maxVisPerGroup);

            for (int r = scrollOff; r < endRow; ++r) {
                const auto& p = *grp.members[static_cast<size_t>(r)];
                std::string rCls = "sb-row";
                if (r == endRow - 1) rCls += " last";
                if (p.isSelf) rCls += " is-self";
                else if (p.isSteamFriend) rCls += " is-friend";
                if (p.isDead) rCls += " is-dead";
                if (p.index == sbCtxPlayerIdx_) rCls += " ctx-active";

                rml += "<div id=\"sb-row-" + std::to_string(p.index) + "\" class=\"" + rCls + "\">";

                // Name Cell
                char idxBuf[8];
                std::snprintf(idxBuf, sizeof(idxBuf), "%02d", r + 1);
                rml += "<div class=\"sb-cell col-name\">";
                rml += "<span class=\"sb-idx\">" + std::string(idxBuf) + "</span><span class=\"sb-idx-bar\"></span>";

                if (showAvatar) {
                    const char* avMod = p.isSelf ? " self" : (p.isSteamFriend ? " friend" : "");
                    if (p.hasAvatarTex && p.steamId64 != 0) {
                        rml += "<img class=\"sb-av" + std::string(avMod) +
                               "\" src=\"$steam_avatar:" + p.steamId64Str + "\" />";
                    } else {
                        char ch = 'A';
                        for (char c : p.name) {
                            unsigned char uc = static_cast<unsigned char>(c);
                            if ((uc >= 'A' && uc <= 'Z') || (uc >= 'a' && uc <= 'z') || (uc >= '0' && uc <= '9')) {
                                ch = static_cast<char>(std::toupper(uc));
                                break;
                            }
                        }
                        rml += "<div class=\"sb-av-fallback" + std::string(avMod) + "\"><span class=\"sb-av-fallback-ch\">" + std::string(1, ch) + "</span></div>";
                    }
                }

                SquadColorRgb sc = WorldTracker::GetSquadColor(p.index, glowColMode);
                rml += "<span class=\"sb-dm\" style=\"background-color: ";
                rml += sc.hex;
                rml += ";\"></span>";
                rml += "<span class=\"sb-pname\">" + EscapeRml(p.name) + "</span>";

                if (p.isSteamFriend) rml += "<span class=\"sb-badge friend\">" + EscapeRml(Tr("sb.badge.friend", "\xE5\xA5\xBD\xE5\x8F\x8B")) + "</span>";
                if (p.adminLevel >= 2) rml += "<span class=\"sb-badge owner\">" + EscapeRml(Tr("sb.badge.owner", "\xE6\x9C\x8D\xE4\xB8\xBB")) + "</span>";
                else if (p.adminLevel == 1) rml += "<span class=\"sb-badge admin\">" + EscapeRml(Tr("sb.badge.admin", "\xE7\xAE\xA1\xE7\x90\x86")) + "</span>";
                if (p.isBot) rml += "<span class=\"sb-badge bot\">" + EscapeRml(Tr("sb.badge.bot", "\xE6\x9C\xBA\xE5\x99\xA8\xE4\xBA\xBA")) + "</span>";
                if (p.isDead) rml += "<span class=\"sb-badge dead\">" + EscapeRml(Tr("sb.badge.dead", "\xE9\x98\xB5\xE4\xBA\xA1")) + "</span>";
                if (p.isMuted) rml += "<span class=\"sb-badge mute\">" + EscapeRml(Tr("sb.badge.mute", "\xE5\xB7\xB2\xE9\x9D\x99\xE9\x9F\xB3")) + "</span>";
                rml += "</div>";

                // SteamID Cell
                if (sidMode > 0) {
                    const std::string& sidText = (sidMode == 2 && !p.steamId64Str.empty()) ? p.steamId64Str : p.steamId2;
                    rml += "<div class=\"sb-cell col-sid\"><span class=\"sb-sid-txt\">" + EscapeRml(sidText) + "</span></div>";
                }

                // HP / AP Cell
                if (showVitals) {
                    rml += "<div class=\"sb-cell col-vitals\">";
                    if (p.isSpectator) {
                        rml += "<span class=\"sb-v-stat\">" + EscapeRml(Tr("sb.vitals.spec", "\xE8\xA7\x82\xE6\x88\x98\xE4\xB8\xAD")) + "</span>";
                    } else if (p.isDead) {
                        rml += "<span class=\"sb-v-stat dead\">" + EscapeRml(Tr("sb.vitals.dead", "\xE9\x98\xB5\xE4\xBA\xA1")) + "</span>";
                    } else if (p.hpHidden) {
                        rml += "<span class=\"sb-v-stat hostile\">" + EscapeRml(Tr("sb.vitals.hostile", "\xE6\x95\x8C\xE5\xAF\xB9")) + "</span>";
                    } else {
                        const int hp = (std::max)(0, p.health);
                        const int ap = (std::max)(0, p.armor);
                        const int hpPct = std::clamp(hp, 0, 100);
                        const int apPct = std::clamp(ap, 0, 100);
                        const bool low = (hp <= 30);
                        rml += "<div class=\"sb-v-nums\"><span class=\"sb-vhp" + std::string(low ? " low" : "") + "\">" + std::to_string(hp) +
                               "</span><span class=\"sb-vap\">" + std::to_string(ap) + "</span></div>";
                        rml += "<div class=\"sb-v-bars\"><div class=\"sb-vbar-bg\"><div class=\"sb-vbar-hp" +
                               std::string(low ? " low" : "") + "\" style=\"width: " + std::to_string(hpPct) + "%;\"></div></div>"
                               "<div class=\"sb-vbar-bg last\"><div class=\"sb-vbar-ap\" style=\"width: " + std::to_string(apPct) + "%;\"></div></div></div>";
                    }
                    rml += "</div>";
                }

                // Score / Deaths / Ping / Loss
                rml += "<div class=\"sb-cell col-score\"><span class=\"sb-num\">" + std::to_string(p.frags) + "</span></div>";
                rml += "<div class=\"sb-cell col-deaths\"><span class=\"sb-num dim\">" + std::to_string(p.deaths) + "</span></div>";
                rml += "<div class=\"sb-cell col-ping" + std::string(showLoss ? "" : " last") + "\"><span class=\"sb-num " +
                       std::string(p.isBot ? "dim" : pingCls(p.ping)) + "\">" +
                       (p.isBot ? std::string("BOT") : std::to_string(p.ping)) + "</span></div>";
                if (showLoss) {
                    rml += "<div class=\"sb-cell col-loss last\"><span class=\"sb-num dim\">" + std::to_string(p.loss) + "%</span></div>";
                }
                rml += "</div>";
            }

            if (totalRows > maxVisPerGroup && gi == 0) {
                float thumbPct = std::clamp(static_cast<float>(maxVisPerGroup) * 100.0f / static_cast<float>(totalRows), 18.0f, 100.0f);
                float topPct = (maxScroll > 0) ? (static_cast<float>(scrollOff) / static_cast<float>(maxScroll)) * (100.0f - thumbPct) : 0.0f;
                char sbSty[64];
                std::snprintf(sbSty, sizeof(sbSty), "top: %.1f%%; height: %.1f%%;", topPct, thumbPct);
                rml += "<div class=\"sb-scroll-bar\"><div class=\"sb-scroll-thumb\" style=\"";
                rml += sbSty;
                rml += "\"></div></div>";
            }
            rml += "</div></div></div></div></div>"; // .sb-rows-wrap, .sb-tbody-split, .sb-table-inner, .sb-table, .sb-section
        }

        // Footer Bar (Single clean right-click hint, zero redundant Tab/Wheel hints)
        rml += "<div class=\"sb-footer\"><div class=\"sb-foot-left\">";
        rml += "<span class=\"sb-foot-k\">" + TrStr("sb.foot.ping", "\xE6\x9C\xAC\xE5\x9C\xB0\xE5\xBB\xB6\xE8\xBF\x9F") + "</span><span class=\"sb-foot-v " +
               std::string(snap.localPing < 75 ? "good" : (snap.localPing < 150 ? "mid" : "bad")) + "\">" + std::to_string(snap.localPing) + " ms</span>";
        rml += "<span class=\"sb-foot-k\">" + TrStr("sb.foot.loss", "\xE4\xB8\xA2\xE5\x8C\x85") + "</span><span class=\"sb-foot-v\">" + std::to_string(snap.localLoss) + "%</span>";
        rml += "<span class=\"sb-foot-k\">" + TrStr("sb.foot.avg_ping", "\xE5\x85\xA8\xE6\x9C\x8D\xE5\x9D\x87\xE5\xBB\xB6\xE8\xBF\x9F") + "</span><span class=\"sb-foot-v mid\">" + std::to_string(snap.avgPing) + " ms</span>";
        rml += "</div><div class=\"sb-foot-right\">";
        rml += "<span class=\"sb-key-cap\">" + TrStr("sb.foot.rmb", "\xE5\x8F\xB3\xE9\x94\xAE") + "</span><span class=\"sb-key-txt\">" + TrStr("sb.foot.rmb_hint", "\xE8\xA7\xA3\xE9\x94\x81\xE9\xBC\xA0\xE6\xA0\x87 / \xE7\x8E\xA9\xE5\xAE\xB6\xE8\xAF\xA6\xE6\x83\x85") + "</span>";
        rml += "</div></div>";

        rml += "</div>"; // .sb-wrap

        // Right-Click Tactical Dossier Context Menu
        if (sbCtxPlayerIdx_ > 0 && snap.pointerMode) {
            const ScoreboardPlayer* target = nullptr;
            for (const auto& p : snap.players) {
                if (p.index == sbCtxPlayerIdx_) { target = &p; break; }
            }
            if (target) {
                char posSty[64];
                std::snprintf(posSty, sizeof(posSty), "left: %ddp; top: %ddp;", sbCtxX_, sbCtxY_);
                rml += "<div id=\"sb-ctx-menu\" style=\"";
                rml += posSty;
                rml += "\"><div class=\"sb-ctx-head\">";
                if (target->hasAvatarTex && target->steamId64 != 0) {
                    rml += "<img class=\"sb-ctx-av\" src=\"$steam_avatar:" + target->steamId64Str + "\" />";
                } else {
                    char ch = 'A';
                    for (char c : target->name) {
                        unsigned char uc = static_cast<unsigned char>(c);
                        if ((uc >= 'A' && uc <= 'Z') || (uc >= 'a' && uc <= 'z') || (uc >= '0' && uc <= '9')) {
                            ch = static_cast<char>(std::toupper(uc));
                            break;
                        }
                    }
                    rml += "<span class=\"sb-ctx-av-fb\">" + std::string(1, ch) + "</span>";
                }
                std::string roleStr = (target->adminLevel >= 2) ? TrStr("sb.role.owner", "\xE6\x9C\x8D\xE4\xB8\xBB")
                                                                : ((target->adminLevel == 1) ? TrStr("sb.role.admin", "\xE7\xAE\xA1\xE7\x90\x86\xE5\x91\x98")
                                                                                             : TrStr("sb.role.agent", "SHD \xE7\x89\xB9\xE5\xB7\xA5"));
                std::string stStr = target->isSpectator ? TrStr("sb.st.spec", "\xE8\xA7\x82\xE6\x88\x98\xE4\xB8\xAD")
                                                        : (target->isDead ? TrStr("sb.st.dead", "\xE5\xB7\xB2\xE9\x98\xB5\xE4\xBA\xA1")
                                                                          : TrStr("sb.st.alive", "\xE5\xAD\x98\xE6\xB4\xBB"));
                std::string subStr = (!target->steamPersona.empty() ? ("Steam: " + target->steamPersona + " · ") : std::string("")) + roleStr + " · " + stStr;
                rml += "<div class=\"sb-ctx-meta\"><span class=\"sb-ctx-name\">" + EscapeRml(target->name) +
                       "</span><span class=\"sb-ctx-sub\">" + EscapeRml(subStr) + "</span></div></div>";

                std::string copyLbl = TrStr("sb.ctx.copy", "\xE5\xA4\x8D\xE5\x88\xB6");
                rml += "<div class=\"sb-ctx-ids\">";
                rml += "<div class=\"sb-ctx-idrow\"><span class=\"sb-ctx-idk\">SteamID</span><span class=\"sb-ctx-idv\">" +
                       EscapeRml(target->steamId2) + "</span><span id=\"sb-ctx-copy-s2\" class=\"sb-ctx-copy\">" + copyLbl + "</span></div>";
                rml += "<div class=\"sb-ctx-idrow last\"><span class=\"sb-ctx-idk\">SteamID64</span><span class=\"sb-ctx-idv\">" +
                       EscapeRml(target->steamId64Str.empty() ? "--" : target->steamId64Str) + "</span><span id=\"sb-ctx-copy-s64\" class=\"sb-ctx-copy\">" + copyLbl + "</span></div>";
                rml += "</div>";

                rml += "<div class=\"sb-ctx-acts\">";
                rml += "<div id=\"sb-ctx-profile\" class=\"sb-ctx-btn\"><span>" + TrStr("sb.ctx.profile", "\xE6\x89\x93\xE5\xBC\x80 Steam \xE4\xB8\xAA\xE4\xBA\xBA\xE4\xB8\xBB\xE9\xA1\xB5") + "</span><span class=\"sb-ctx-hint\">Steam</span></div>";
                rml += "<div id=\"sb-ctx-copy-url\" class=\"sb-ctx-btn\"><span>" + TrStr("sb.ctx.copy_url", "\xE5\xA4\x8D\xE5\x88\xB6\xE4\xB8\xAA\xE4\xBA\xBA\xE4\xB8\xBB\xE9\xA1\xB5\xE9\x93\xBE\xE6\x8E\xA5") + "</span><span class=\"sb-ctx-hint\">URL</span></div>";
                rml += "<div id=\"sb-ctx-copy-name\" class=\"sb-ctx-btn\"><span>" + TrStr("sb.ctx.copy_name", "\xE5\xA4\x8D\xE5\x88\xB6\xE7\x8E\xA9\xE5\xAE\xB6\xE5\x90\x8D\xE7\xA7\xB0") + "</span><span class=\"sb-ctx-hint\">" + EscapeRml(Tr("sb.ctx.hint_name", "\xE5\x90\x8D\xE7\xA7\xB0")) + "</span></div>";
                if (!target->isSelf) {
                    rml += "<div class=\"sb-ctx-sep\"></div>";
                    rml += "<div id=\"sb-ctx-mute\" class=\"sb-ctx-btn\"><span>" +
                           (target->isMuted ? TrStr("sb.ctx.unmute", "\xE5\x8F\x96\xE6\xB6\x88\xE5\xB1\x8F\xE8\x94\xBD\xE8\xAF\xAD\xE9\x9F\xB3")
                                            : TrStr("sb.ctx.mute", "\xE5\xB1\x8F\xE8\x94\xBD\xE8\xAF\xA5\xE7\x8E\xA9\xE5\xAE\xB6\xE8\xAF\xAD\xE9\x9F\xB3")) +
                           "</span><span class=\"sb-ctx-hint\">" +
                           EscapeRml(target->isMuted ? Tr("sb.ctx.hint_unmute", "\xE8\xA7\xA3\xE9\x99\xA4") : Tr("sb.ctx.hint_mute", "\xE9\x9D\x99\xE9\x9F\xB3")) + "</span></div>";
                    rml += "<div id=\"sb-ctx-votekick\" class=\"sb-ctx-btn danger\"><span>" + TrStr("sb.ctx.votekick", "\xE5\x8F\x91\xE8\xB5\xB7\xE8\xB8\xA2\xE5\x87\xBA\xE6\x8A\x95\xE7\xA5\xA8") + "</span><span class=\"sb-ctx-hint\">votekick</span></div>";
                }
                rml += "</div></div>";
            }
        }

        if (tracker.HasActiveToast(now)) {
            rml += "<div class=\"sb-toast\">" + EscapeRml(tracker.GetToastText()) + "</div>";
        }

        rml += "</div>"; // .sb-backdrop

        if (rml != lastScoreboardRml_) {
            sbEl->SetInnerRML(rml);
            lastScoreboardRml_ = std::move(rml);
            domRebuilt = true;
        }
    }

    // Apply silky per-frame Division 2 boot-in / fade-out + SHD topbar sweep + dossier pop-in.
    // Once settled (sbAnim_ >= 0.995f), transform snaps to "none" so text stays 100% pixel-crisp!
    const float invAnim = 1.0f - sbAnim_;
    const float ease = 1.0f - invAnim * invAnim * invAnim;

    char opBuf[24];
    std::snprintf(opBuf, sizeof(opBuf), "%.2f", ease);
    SetPropCached(sbEl, "sb.op", "opacity", opBuf);

    if (Rml::Element* wrapEl = overlayDoc_->GetElementById("sb-wrap")) {
        char tfBuf[64];
        if (sbAnim_ >= 0.995f) {
            std::snprintf(tfBuf, sizeof(tfBuf), "none");
        } else {
            const float slideY = wantVisible ? (-14.0f * (1.0f - ease)) : (-8.0f * (1.0f - ease));
            const float sc = 0.972f + 0.028f * ease;
            std::snprintf(tfBuf, sizeof(tfBuf), "translateY(%.1fdp) scale(%.3f)", slideY, sc);
        }
        if (domRebuilt) {
            wrapEl->SetProperty("transform", tfBuf);
            propCache_["sb.wrap.tf"] = tfBuf;
        } else {
            SetPropCached(wrapEl, "sb.wrap.tf", "transform", tfBuf);
        }
    }

    // Smooth 0.12s ease-out pop-in for right-click Tactical Dossier context menu
    if (sbCtxPlayerIdx_ > 0) {
        if (Rml::Element* ctxEl = overlayDoc_->GetElementById("sb-ctx-menu")) {
            const float ct = std::clamp(static_cast<float>(now - sbCtxOpenAt_) / 0.12f, 0.0f, 1.0f);
            const float cinv = 1.0f - ct;
            const float ce = 1.0f - cinv * cinv * cinv;
            char cOpBuf[24], cTfBuf[64];
            std::snprintf(cOpBuf, sizeof(cOpBuf), "%.2f", ce);
            if (ct >= 0.995f) {
                std::snprintf(cTfBuf, sizeof(cTfBuf), "none");
            } else {
                std::snprintf(cTfBuf, sizeof(cTfBuf), "translateY(%.1fdp) scale(%.3f)", -6.0f * (1.0f - ce), 0.96f + 0.04f * ce);
            }
            if (domRebuilt) {
                ctxEl->SetProperty("opacity", cOpBuf);
                ctxEl->SetProperty("transform", cTfBuf);
                propCache_["sb.ctx.o"] = cOpBuf;
                propCache_["sb.ctx.tf"] = cTfBuf;
            } else {
                SetPropCached(ctxEl, "sb.ctx.o", "opacity", cOpBuf);
                SetPropCached(ctxEl, "sb.ctx.tf", "transform", cTfBuf);
            }
        }
    }
}

void UiHost::UpdateSquadDom() {
    if (!overlayDoc_) return;

    const auto& tracker = WorldTracker::Instance();
    const auto& hs = GetHudState();
    const double now = hs.elapsedTime;
    const float dt = std::clamp(hs.deltaTime, 0.001f, 0.05f);
    const int baseHp = GetBaseMaxHealth();
    const int baseAp = GetBaseMaxArmor();

    // 1. Bottom-Right Frameless Division 2 Squad Roster (Left = XP Level, Right = Distance)
    if (Rml::Element* squadEl = overlayDoc_->GetElementById("squad-slot")) {
        const auto& squad = tracker.GetSquad2D();
        const bool sbBlocking = ScoreboardTracker::Instance().IsVisible() && !ConfigMenu::Instance().IsDragMode();
        const bool wantSquadShow = IsSquad2dEnabled() && GetSquadMaxCount() > 0 && !squad.empty() && !sbBlocking;
        const bool visibilityChanged = (wantSquadShow != squadWasShown_);
        if (wantSquadShow && !squadWasShown_) {
            squadAppear_ = 0.0f;
        }
        squadWasShown_ = wantSquadShow;
        if (wantSquadShow) {
            squadAppear_ = (std::min)(1.0f, squadAppear_ + dt * 5.0f);
        } else {
            squadAppear_ = 0.0f;
        }
        const float sqInv = 1.0f - squadAppear_;
        const float sqEase = 1.0f - sqInv * sqInv * sqInv;

        char srBuf[24], sbBuf[24], ssBuf[64], soBuf[20];
        std::snprintf(srBuf, sizeof(srBuf), "%.2f%%", (std::max)(0.0f, 100.0f - GetSquadXPercent()));
        std::snprintf(sbBuf, sizeof(sbBuf), "%.2f%%", (std::max)(0.0f, 100.0f - GetSquadYPercent()));
        if (squadAppear_ >= 0.995f) {
            std::snprintf(ssBuf, sizeof(ssBuf), "scale(%.2f)", GetSquadScale());
        } else {
            std::snprintf(ssBuf, sizeof(ssBuf), "translateX(%.1fdp) scale(%.2f)", (1.0f - sqEase) * 14.0f, GetSquadScale());
        }
        std::snprintf(soBuf, sizeof(soBuf), "%.2f", sqEase);
        SetPropCached(squadEl, "sq.r", "right", srBuf);
        SetPropCached(squadEl, "sq.b", "bottom", sbBuf);
        SetPropCached(squadEl, "sq.s", "transform", ssBuf);
        SetPropCached(squadEl, "sq.o", "opacity", soBuf);

        // Always advance lightweight C++ damage trails / flash stamps every frame (zero DOM cost),
        // and collect low-HP player indices for zero-rebuild in-place vbar pulsing.
        int lowPulseSlots[32];
        int lowPulseCount = 0;
        if (wantSquadShow) {
            for (const auto& tm : squad) {
                if (tm.playerIndex < 1 || tm.playerIndex > 32) continue;
                const bool isDead = (tm.health <= 0);
                const bool isLow = (!isDead && tm.health * 100 <= baseHp * 35);
                const float curHp = static_cast<float>((std::max)(0, tm.health));
                const float curAp = static_cast<float>((std::max)(0, tm.armor));
                auto& sa = squadAnim_[tm.playerIndex];
                if (!sa.seen) {
                    sa.seen = true;
                    sa.prevHp = tm.health;
                    sa.prevAp = tm.armor;
                    sa.trailingHp = curHp;
                    sa.trailingAp = curAp;
                } else {
                    if (tm.health < sa.prevHp) sa.hitAt = now;
                    if (tm.armor < sa.prevAp) sa.apHitAt = now;
                    if (sa.prevHp > 0 && tm.health <= 0) sa.downAt = now;
                    else if (sa.prevHp <= 0 && tm.health > 0) sa.reviveAt = now;
                    sa.prevHp = tm.health;
                    sa.prevAp = tm.armor;

                    if (curHp < sa.trailingHp) {
                        const float gap = sa.trailingHp - curHp;
                        const float spd = (std::max)(68.0f, gap * 3.0f);
                        sa.trailingHp = (std::max)(curHp, sa.trailingHp - dt * spd);
                    } else {
                        sa.trailingHp = curHp;
                    }
                    if (curAp < sa.trailingAp) {
                        const float gap = sa.trailingAp - curAp;
                        const float spd = (std::max)(68.0f, gap * 3.0f);
                        sa.trailingAp = (std::max)(curAp, sa.trailingAp - dt * spd);
                    } else {
                        sa.trailingAp = curAp;
                    }
                }
                const bool hitFlash = (!isDead && (now - sa.hitAt) >= 0.0 && (now - sa.hitAt) < 0.28);
                const bool reviveFlash = (!isDead && (now - sa.reviveAt) >= 0.0 && (now - sa.reviveAt) < 0.60);
                if (isLow && !hitFlash && !reviveFlash && lowPulseCount < 32) {
                    lowPulseSlots[lowPulseCount++] = tm.playerIndex;
                }
            }
        }

        // Gate full SetInnerRML DOM rebuilds to ~12.5 Hz (80ms) unless visibility or roster size changed!
        // Prevents 144Hz full overlayDoc_ layout invalidation when teammates move, take hits, or sit at low HP.
        const bool dueForDomSync = visibilityChanged ||
                                   (wantSquadShow && squad.size() != lastSquadCount_) ||
                                   (wantSquadShow && (now - lastSquadDomAt_ >= 0.080 || now < lastSquadDomAt_)) ||
                                   (!wantSquadShow && !lastSquadRml_.empty());

        if (dueForDomSync) {
            lastSquadDomAt_ = now;
            lastSquadCount_ = wantSquadShow ? squad.size() : 0;

            std::string rml;
            if (wantSquadShow) {
                rml.reserve(squad.size() * 640);
                const bool multiCol = (squad.size() > 6);
                auto appendSquadRow = [&](size_t idx, bool compact) {
                    const auto& tm = squad[idx];
                    const bool isDead = (tm.health <= 0);
                    const bool isLow = (!isDead && tm.health * 100 <= baseHp * 35);

                    const float curHp = static_cast<float>((std::max)(0, tm.health));
                    const float curAp = static_cast<float>((std::max)(0, tm.armor));
                    float trailHp = curHp;
                    float trailAp = curAp;
                    bool hitFlash = false;
                    bool apHitFlash = false;
                    bool downFlash = false;
                    bool reviveFlash = false;
                    if (tm.playerIndex >= 1 && tm.playerIndex <= 32) {
                        const auto& sa = squadAnim_[tm.playerIndex];
                        trailHp = sa.trailingHp;
                        trailAp = sa.trailingAp;
                        hitFlash = (!isDead && (now - sa.hitAt) >= 0.0 && (now - sa.hitAt) < 0.28);
                        apHitFlash = (!isDead && (now - sa.apHitAt) >= 0.0 && (now - sa.apHitAt) < 0.22);
                        downFlash = (isDead && (now - sa.downAt) >= 0.0 && (now - sa.downAt) < 0.45);
                        reviveFlash = (!isDead && (now - sa.reviveAt) >= 0.0 && (now - sa.reviveAt) < 0.60);
                    }

                    std::string rowCls = compact ? "squad-row compact" : "squad-row";
                    if (isDead) rowCls += " dead";
                    else if (isLow) rowCls += " low";
                    if (hitFlash) rowCls += " hit-flash";
                    if (downFlash) rowCls += " down-flash";
                    if (reviveFlash) rowCls += " revive-flash";

                    std::string shortName = tm.name;
                    size_t maxLen = compact ? 13 : 18;
                    if (shortName.size() > maxLen) shortName.resize(maxLen);

                    rml += "<div class=\"" + rowCls + "\">";
                    rml += "<div class=\"squad-left-col\">";
                    if (isDead) {
                        rml += "<span class=\"squad-dead-x\">-x-</span>";
                    } else if (tm.level > 0) {
                        rml += "<span class=\"squad-left-num\">" + std::to_string(tm.level) + "</span>";
                    } else {
                        char nbuf[16];
                        std::snprintf(nbuf, sizeof(nbuf), "%02d", static_cast<int>(idx + 1));
                        rml += "<span class=\"squad-left-num\">" + std::string(nbuf) + "</span>";
                    }
                    rml += "</div>";

                    rml += "<div class=\"squad-main-col\">";
                    rml += "<div class=\"squad-name-line\"><div";
                    if (isLow && !hitFlash && !reviveFlash && tm.playerIndex >= 1 && tm.playerIndex <= 32) {
                        rml += " id=\"sq-vb-" + std::to_string(tm.playerIndex) + "\"";
                    }
                    rml += " class=\"squad-vbar\"></div>";
                    if (IsAllyGlowEnabled() || IsTm3dDiamondEnabled()) {
                        SquadColorRgb sc = WorldTracker::GetSquadColor(tm.playerIndex, GetAllyGlowColorMode());
                        rml += "<div class=\"squad-color-dm\" style=\"background-color: ";
                        rml += sc.hex;
                        rml += ";\"></div>";
                    }
                    rml += "<span class=\"squad-name\">" + EscapeRml(shortName) + "</span>";
                    if (isDead) {
                        rml += "<span class=\"squad-dist-mini dead\">DOWN</span>";
                    } else if (tm.hasWorldPos && tm.distMeters < 500.0f) {
                        char dbuf[20];
                        std::snprintf(dbuf, sizeof(dbuf), "%dm", static_cast<int>(std::lround(tm.distMeters)));
                        rml += "<span class=\"squad-dist-mini\">" + std::string(dbuf) + "</span>";
                    }
                    rml += "</div>";

                    // Live-elastic Division 2 barcode armor (6 white base + dynamic compressed blue bonus bars!)
                    // Optimization: full segments use flat CSS class (.full / .full-over) with ZERO child DOM nodes!
                    constexpr int kBaseSegs = 6;
                    const int kMaxBonusSegs = compact ? 8 : 12;
                    const float apStep = static_cast<float>(baseAp) / static_cast<float>(kBaseSegs);
                    const float maxShownAp = isDead ? 0.0f : (std::max)(curAp, trailAp);
                    const float maxOverAp = (std::max)(0.0f, maxShownAp - static_cast<float>(baseAp));
                    const float curOverAp = isDead ? 0.0f : (std::max)(0.0f, curAp - static_cast<float>(baseAp));

                    int bonusSegs = 0;
                    float bonusStep = apStep;
                    if (maxOverAp > 0.01f) {
                        float exactBars = 0.0f;
                        const float tier1 = 9.0f * apStep;
                        const float tier2 = 33.0f * apStep;
                        if (maxOverAp <= tier1) {
                            exactBars = maxOverAp / apStep;
                        } else if (maxOverAp <= tier2) {
                            exactBars = 9.0f + (maxOverAp - tier1) / (3.0f * apStep);
                        } else {
                            exactBars = 17.0f + (maxOverAp - tier2) / (10.0f * apStep);
                        }
                        bonusSegs = std::clamp(static_cast<int>(std::lround(exactBars)), 1, kMaxBonusSegs);
                        bonusStep = maxOverAp / static_cast<float>(bonusSegs);
                    }
                    const int totalApSegs = kBaseSegs + bonusSegs;

                    std::string apRowCls = "squad-ap-row";
                    if (totalApSegs > 12) apRowCls += " barcode";
                    else if (totalApSegs > 8) apRowCls += " dense";
                    if (apHitFlash) apRowCls += " ap-hit";

                    rml += "<div class=\"" + apRowCls + "\">";
                    for (int i = 0; i < totalApSegs; ++i) {
                        const bool isBonus = (i >= kBaseSegs);
                        float fillPct = 0.0f;
                        float trailPct = 0.0f;
                        if (!isDead) {
                            if (!isBonus) {
                                const float segStart = static_cast<float>(i) * apStep;
                                fillPct = std::clamp((curAp - segStart) / apStep, 0.0f, 1.0f) * 100.0f;
                                trailPct = std::clamp((maxShownAp - segStart) / apStep, 0.0f, 1.0f) * 100.0f;
                            } else {
                                const float segStart = static_cast<float>(i - kBaseSegs) * bonusStep;
                                fillPct = std::clamp((curOverAp - segStart) / bonusStep, 0.0f, 1.0f) * 100.0f;
                                trailPct = std::clamp((maxOverAp - segStart) / bonusStep, 0.0f, 1.0f) * 100.0f;
                            }
                        }
                        if (fillPct >= 99.5f) {
                            rml += isBonus ? "<div class=\"squad-ap-seg bonus full-over\"></div>"
                                           : "<div class=\"squad-ap-seg full\"></div>";
                        } else if (fillPct <= 0.5f && trailPct <= 0.5f) {
                            rml += isBonus ? "<div class=\"squad-ap-seg bonus\"></div>"
                                           : "<div class=\"squad-ap-seg\"></div>";
                        } else {
                            rml += isBonus ? "<div class=\"squad-ap-seg bonus\">" : "<div class=\"squad-ap-seg\">";
                            if (trailPct > fillPct + 0.5f) {
                                char tbuf[20];
                                std::snprintf(tbuf, sizeof(tbuf), "%.0f%%", trailPct);
                                rml += "<div class=\"squad-ap-trail\" style=\"width: ";
                                rml += tbuf;
                                rml += ";\"></div>";
                            }
                            if (fillPct > 0.5f) {
                                char wbuf[20];
                                std::snprintf(wbuf, sizeof(wbuf), "%.0f%%", fillPct);
                                rml += isBonus ? "<div class=\"squad-ap-fill over\" style=\"width: "
                                               : "<div class=\"squad-ap-fill\" style=\"width: ";
                                rml += wbuf;
                                rml += ";\"></div>";
                            }
                            rml += "</div>";
                        }
                    }
                    rml += "</div>";

                    // Dynamic-max Health Bar + Adaptive White Damage Trail
                    rml += "<div class=\"squad-hp-track\">";
                    if (!isDead) {
                        const float maxShownHp = (std::max)(curHp, trailHp);
                        const bool hasOverScale = (maxShownHp > static_cast<float>(baseHp));
                        const float denom = hasOverScale ? maxShownHp : static_cast<float>(baseHp);
                        if (trailHp > curHp + 0.5f) {
                            float trPct = std::clamp(trailHp * 100.0f / denom, 0.0f, 100.0f);
                            char tbuf[20];
                            std::snprintf(tbuf, sizeof(tbuf), "%.1f%%", trPct);
                            rml += "<div class=\"squad-hp-trail\" style=\"width: ";
                            rml += tbuf;
                            rml += ";\"></div>";
                        }
                        if (curHp > static_cast<float>(baseHp)) {
                            float basePct = std::clamp(static_cast<float>(baseHp) * 100.0f / denom, 0.0f, 100.0f);
                            float overPct = std::clamp((curHp - static_cast<float>(baseHp)) * 100.0f / denom, 0.0f, 100.0f);
                            char bbuf[20], obuf[20];
                            std::snprintf(bbuf, sizeof(bbuf), "%.1f%%", basePct);
                            std::snprintf(obuf, sizeof(obuf), "%.1f%%", overPct);
                            rml += "<div class=\"squad-hp-fill\" style=\"width: ";
                            rml += bbuf;
                            rml += ";\"></div><div class=\"squad-hp-over\" style=\"left: ";
                            rml += bbuf;
                            rml += "; width: ";
                            rml += obuf;
                            rml += ";\"></div>";
                        } else {
                            float hpPct = std::clamp(curHp * 100.0f / denom, 0.0f, 100.0f);
                            char hbuf[20];
                            std::snprintf(hbuf, sizeof(hbuf), "%.1f%%", hpPct);
                            rml += isLow ? "<div class=\"squad-hp-fill low\" style=\"width: "
                                         : "<div class=\"squad-hp-fill\" style=\"width: ";
                            rml += hbuf;
                            rml += ";\"></div>";
                        }
                    }
                    rml += "<div class=\"squad-hp-cap\"></div></div>";
                    rml += "</div></div>";
                };

                if (!multiCol) {
                    rml += "<div class=\"squad-wrap\">";
                    for (size_t idx = 0; idx < squad.size(); ++idx) {
                        appendSquadRow(idx, false);
                    }
                    if (tracker.GetTotalTeammateCount() > static_cast<int>(squad.size())) {
                        rml += "<div class=\"squad-more\">+" +
                               std::to_string(tracker.GetTotalTeammateCount() - static_cast<int>(squad.size())) +
                               " AGENTS</div>";
                    }
                    rml += "</div>";
                } else {
                    // Wild 0-32 multi-column compact squad roster (8 rows/column, up to 4 columns growing leftward!)
                    constexpr size_t kPerCol = 8;
                    rml += "<div class=\"squad-grid\">";
                    for (size_t colStart = 0; colStart < squad.size(); colStart += kPerCol) {
                        size_t colEnd = (std::min)(squad.size(), colStart + kPerCol);
                        rml += "<div class=\"squad-col\">";
                        for (size_t idx = colStart; idx < colEnd; ++idx) {
                            appendSquadRow(idx, true);
                        }
                        if (colEnd == squad.size() &&
                            tracker.GetTotalTeammateCount() > static_cast<int>(squad.size())) {
                            rml += "<div class=\"squad-more\">+" +
                                   std::to_string(tracker.GetTotalTeammateCount() - static_cast<int>(squad.size())) +
                                   " AGENTS</div>";
                        }
                        rml += "</div>";
                    }
                    rml += "</div>";
                }
            }
            if (rml != lastSquadRml_) {
                squadEl->SetInnerRML(rml);
                lastSquadRml_ = std::move(rml);
            }
        }

        // Zero-rebuild in-place low-HP warning bar pulse (updates opacity directly without SetInnerRML!)
        if (wantSquadShow && lowPulseCount > 0) {
            const float pulse = 0.52f + 0.48f * (0.5f + 0.5f * std::sin(static_cast<float>(now) * 5.6f));
            char pvBuf[16];
            std::snprintf(pvBuf, sizeof(pvBuf), "%.2f", pulse);
            for (int i = 0; i < lowPulseCount; ++i) {
                if (Rml::Element* vbEl = overlayDoc_->GetElementById("sq-vb-" + std::to_string(lowPulseSlots[i]))) {
                    vbEl->SetProperty("opacity", pvBuf);
                }
            }
        }
    }

    const float worldDpi = std::clamp(static_cast<float>(GetHudState().screenHeight) / 1080.0f, 0.72f, 2.0f);

    // 2. Pre-allocated 16-Slot 3D World Teammate & PvP Rogue Nameplates (with anti-overlap stacking & rich customization!)
    const auto& squad3d = tracker.GetSquad3D();
    const float tmScale = GetTm3dScale();
    const float tmAlphaBase = GetTm3dAlpha();
    const int tmDistMode = GetTm3dDistMode();
    const bool tmShowDiamond = IsTm3dDiamondEnabled();

    auto trimUtf8 = [](const std::string& src, size_t maxBytes) -> std::string {
        if (src.size() <= maxBytes) return src;
        size_t cut = maxBytes;
        while (cut > 0 && (static_cast<unsigned char>(src[cut]) & 0xC0) == 0x80) {
            --cut;
        }
        return src.substr(0, cut);
    };

    for (int i = 0; i < 16; ++i) {
        bool wantVis = (i < static_cast<int>(squad3d.size())) && squad3d[static_cast<size_t>(i)].onScreen;
        if (!wantVis && !tm3dVisible_[i]) continue;

        char idBuf[16];
        std::snprintf(idBuf, sizeof(idBuf), "tm3d-%d", i);
        Rml::Element* el = overlayDoc_->GetElementById(idBuf);
        if (!el) continue;

        if (wantVis) {
            const auto& tm = squad3d[static_cast<size_t>(i)];
            if (!tm3dVisible_[i]) {
                el->SetClass("hidden", false);
                tm3dVisible_[i] = true;
            }
            el->SetClass("rogue", tm.isRogue);
            el->SetClass("behind-wall", tm.behindWall);
            el->SetClass("compact", tm.compactPill);

            float anchorX = tm.screenX;
            float anchorY = tm.screenY;
            char trBuf[80];
            if (tm.compactPill) {
                std::snprintf(trBuf, sizeof(trBuf), "translateX(-50%%) translateY(-50%%) scale(%.2f)", tmScale);
            } else {
                float barW = (tm.isRogue ? 82.0f : 78.0f) * tm.screenScale * tmScale * worldDpi;
                anchorX = tm.screenX - barW * 0.5f;
                float yOff = tm.isRogue ? (11.5f * tm.screenScale * tmScale * worldDpi + 2.5f * worldDpi) : (2.5f * worldDpi);
                anchorY = tm.screenY - yOff;
                std::snprintf(trBuf, sizeof(trBuf), "translateY(-100%%) scale(%.2f)", tmScale);
            }

            float finalAlpha = std::clamp(tmAlphaBase * (tm.behindWall ? 0.90f : 1.0f), 0.15f, 1.0f);
            char xBuf[24], yBuf[24], opBuf[16], kx[16], ky[16], kt[16], ko[16];
            std::snprintf(xBuf, sizeof(xBuf), "%.1fpx", anchorX * kUiSupersample);
            std::snprintf(yBuf, sizeof(yBuf), "%.1fpx", anchorY * kUiSupersample);
            std::snprintf(opBuf, sizeof(opBuf), "%.2f", finalAlpha);
            std::snprintf(kx, sizeof(kx), "tm%d.l", i);
            std::snprintf(ky, sizeof(ky), "tm%d.t", i);
            std::snprintf(kt, sizeof(kt), "tm%d.tr", i);
            std::snprintf(ko, sizeof(ko), "tm%d.op", i);
            SetPropCached(el, kx, "left", xBuf);
            SetPropCached(el, ky, "top", yBuf);
            SetPropCached(el, kt, "transform", trBuf);
            SetPropCached(el, ko, "opacity", opBuf);

            std::string shortName = trimUtf8(tm.name, 16);

            std::string inner;
            if (tm.isRogue) {
                inner += "<span class=\"tm3d-rogue-badge\">ROGUE</span>";
            } else if (tmShowDiamond) {
                SquadColorRgb sc = WorldTracker::GetSquadColor(tm.playerIndex, GetAllyGlowColorMode());
                inner += "<span class=\"tm3d-dm\" style=\"background-color: ";
                inner += sc.hex;
                inner += ";\"></span>";
            }
            inner += "<span class=\"tm3d-name\">" + EscapeRml(shortName) + "</span>";
            const bool showDist = (!tm.isRogue) &&
                                  ((tmDistMode == 1) || (tmDistMode == 0 && tm.behindWall)) &&
                                  tm.distMeters < 500.0f;
            if (showDist) {
                inner += "<span class=\"tm3d-dist\">" +
                         std::to_string(static_cast<int>(std::lround(tm.distMeters))) + "m</span>";
            }
            if (inner != lastTm3dRml_[i]) {
                el->SetInnerRML(inner);
                lastTm3dRml_[i] = std::move(inner);
            }
        } else {
            el->SetClass("hidden", true);
            el->SetClass("rogue", false);
            el->SetClass("behind-wall", false);
            el->SetClass("compact", false);
            tm3dVisible_[i] = false;
        }
    }

    // 3. Pre-allocated 8-Slot 3D Monster Overhead Nameplates (left-aligned to HP bar left edge!)
    const auto& mobBars = tracker.GetMobBars();
    int mobNameUsed = 0;
    if (IsWorldMobNameEnabled() && IsWorldMobHpEnabled()) {
        for (const auto& mb : mobBars) {
            if (mobNameUsed >= 8) break;
            if (!mb.visible || mb.alpha <= 0.05f || mb.displayName.empty()) continue;

            char idBuf[16];
            std::snprintf(idBuf, sizeof(idBuf), "mobname-%d", mobNameUsed);
            Rml::Element* el = overlayDoc_->GetElementById(idBuf);
            if (!el) continue;

            if (!mobNameVisible_[mobNameUsed]) {
                el->SetClass("hidden", false);
                el->SetProperty("display", "flex");
                mobNameVisible_[mobNameUsed] = true;
            }
            el->SetClass("ally", mb.isAlly);
            el->SetClass("boss", mb.isBoss && !mb.isAlly);
            el->SetClass("machine", mb.isMachine && !mb.isAlly);

            float barW = mb.barWidthPx * worldDpi;
            float leftScreenX = mb.screenX - barW * 0.5f;
            char xBuf[24], yBuf[24], opBuf[16], kx[16], ky[16], ko[16];
            std::snprintf(xBuf, sizeof(xBuf), "%.1fpx", leftScreenX * kUiSupersample);
            std::snprintf(yBuf, sizeof(yBuf), "%.1fpx", (mb.screenY - 5.5f) * kUiSupersample);
            std::snprintf(opBuf, sizeof(opBuf), "%.2f", mb.alpha);
            std::snprintf(kx, sizeof(kx), "mb%d.l", mobNameUsed);
            std::snprintf(ky, sizeof(ky), "mb%d.t", mobNameUsed);
            std::snprintf(ko, sizeof(ko), "mb%d.o", mobNameUsed);
            SetPropCached(el, kx, "left", xBuf);
            SetPropCached(el, ky, "top", yBuf);
            SetPropCached(el, ko, "opacity", opBuf);

            std::string shortName = mb.displayName;
            if (shortName.size() > 20) shortName.resize(20);
            std::string inner = "<span class=\"mob3d-ico\"></span><span class=\"mob3d-sep\"></span><span class=\"mob3d-txt\">" +
                                EscapeRml(shortName) + "</span>";
            if (inner != lastMobNameRml_[mobNameUsed]) {
                el->SetInnerRML(inner);
                lastMobNameRml_[mobNameUsed] = std::move(inner);
            }
            ++mobNameUsed;
        }
    }
    for (int i = mobNameUsed; i < 8; ++i) {
        if (!mobNameVisible_[i]) continue;
        char idBuf[16];
        std::snprintf(idBuf, sizeof(idBuf), "mobname-%d", i);
        if (Rml::Element* el = overlayDoc_->GetElementById(idBuf)) {
            el->SetClass("hidden", true);
            el->SetProperty("display", "none");
        }
        mobNameVisible_[i] = false;
    }
}

void UiHost::PopulateCustomSlot(TacSlotVm& out, const std::string& key, int hp, int baseHp, int ap, int baseAp) {
    const auto& s = GetHudState();
    if (key == "hp") {
        out.tag = "HP";
        out.value = std::to_string(hp);
        out.accent = (hp > 0 && hp * 100 <= baseHp * 25)
                         ? "alert"
                         : ((hp > 0 && hp * 100 <= baseHp * 50) ? "orange" : (hp > baseHp ? "green" : ""));
    } else if (key == "ap") {
        out.tag = "AP";
        out.value = std::to_string(ap);
        out.accent = (ap > baseAp) ? "blue" : "";
    } else if (key == "fl") {
        out.tag = "FL";
        out.value = std::to_string(std::clamp(s.flashlightBattery, 0, 100));
        out.accent = s.flashlightOn ? "orange" : "";
    } else if (key == "spd") {
        int spd = static_cast<int>(std::lround(s.horizontalSpeed));
        out.tag = "SPD";
        out.value = std::to_string((std::max)(0, spd));
        if (IsSpdColorEnabled()) {
            const bool freshGain = ((s.elapsedTime - s.lastJumpAt) <= 1.15) && (spd >= 265) && (s.jumpSpeedDelta >= 6.0f);
            if (spd >= 420) {
                out.accent = "blue";
            } else if (freshGain) {
                out.accent = "green";
            } else if (spd >= 310) {
                out.accent = "orange";
            } else {
                out.accent = "";
            }
        } else {
            out.accent = "";
        }
    } else if (key == "fps") {
        out.tag = "FPS";
        out.value = std::to_string(static_cast<int>(std::lround(smoothFps_)));
        out.accent = (smoothFps_ < 45.0f) ? "alert" : "";
    } else if (key == "ping") {
        out.tag = "PNG";
        if (s.pingMs > 0) {
            out.value = std::to_string(s.pingMs) + "ms";
            out.accent = (s.pingMs >= 180) ? "alert" : (s.pingMs >= 95 ? "orange" : "green");
        } else {
            out.value = "LAN";
            out.accent = "green";
        }
    } else if (key == "time") {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        char tbuf[16];
        std::snprintf(tbuf, sizeof(tbuf), "%02u:%02u",
                      static_cast<unsigned>(st.wHour), static_cast<unsigned>(st.wMinute));
        out.tag = "CLK";
        out.value = tbuf;
        out.accent = "";
    } else if (key == "mapt") {
        out.tag = "MAP";
        if (s.hasTimeEnd) {
            int elapsedSince = static_cast<int>(std::floor((std::max)(0.0, s.elapsedTime - s.timeEndUpdatedAt)));
            int rem = (std::max)(0, s.timeEndSec - elapsedSince);
            char mbuf[16];
            if (rem >= 3600) {
                std::snprintf(mbuf, sizeof(mbuf), "%d:%02d", rem / 3600, (rem % 3600) / 60);
            } else {
                std::snprintf(mbuf, sizeof(mbuf), "%02d:%02d", rem / 60, rem % 60);
            }
            out.value = mbuf;
            out.accent = (rem <= 60) ? "alert" : (rem <= 300 ? "orange" : "");
        } else {
            out.value = "--:--";
            out.accent = "";
        }
    } else if (key == "wpn") {
        out.tag = "WPN";
        out.value = dmWeaponName_.size() > 6 ? dmWeaponName_.substr(0, 6) : dmWeaponName_;
        out.accent = "";
    } else if (key == "slot") {
        char buf[12];
        std::snprintf(buf, sizeof(buf), "%02d", (std::max)(0, s.weaponSlot));
        out.tag = "SLT";
        out.value = buf;
        out.accent = "orange";
    } else if (key == "alt") {
        out.tag = "ALT";
        out.value = dmAltText_;
        out.accent = dmHasAltAmmo_ ? "orange" : "";
    } else if (key == "ecco") {
        out.tag = "$";
        if (s.credits.active) {
            int64_t v = s.credits.balance;
            int64_t av = (v < 0) ? -v : v;
            char buf[24];
            if (av >= 1000000) {
                std::snprintf(buf, sizeof(buf), "%.2fM", static_cast<double>(v) / 1000000.0);
            } else if (av >= 10000) {
                std::snprintf(buf, sizeof(buf), "%.1fK", static_cast<double>(v) / 1000.0);
            } else {
                std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(v));
            }
            out.value = buf;
            out.accent = (v < 0) ? "alert" : "orange";
        } else {
            out.value = "--";
            out.accent = "";
        }
    } else {
        out.tag.clear();
        out.value.clear();
        out.accent.clear();
    }
}

GLuint UiHost::CaptureBlurredBackdrop() {
    if (!metaRenderer_ || !IsBlurEnabled()) return 0;

    FBO_Container_t* finalFbo = metaRenderer_->GetFinalBufferFBO();
    FBO_Container_t* down0 = metaRenderer_->GetDownSampleFBO(0);
    FBO_Container_t* blur0 = metaRenderer_->GetBlurPassFBO(0, 0);
    FBO_Container_t* blur1 = metaRenderer_->GetBlurPassFBO(0, 1);

    if (!finalFbo || !down0 || !blur0 || !blur1 || !finalFbo->s_hBackBufferTex || !blur1->s_hBackBufferTex) {
        return 0;
    }

    metaRenderer_->DownSample(finalFbo, nullptr, down0, true, false);
    // Single separable H+V Gaussian pass on downsampled FBO (halves blur GPU cost while keeping smooth frosted glass!)
    metaRenderer_->BlurPass(down0, blur0, 1.0f, false);
    metaRenderer_->BlurPass(blur0, blur1, 1.0f, true);

    return blur1->s_hBackBufferTex;
}

void UiHost::RenderFromMetaRenderer() {
    if (!usingMetaRenderer_ || !metaRenderer_) return;
    if (!IsHudVisibleNow()) return;
    // Normal gameplay renders in HUD_Redraw (BEFORE VGUI2 ChatInput, Chinese IME popup & Scoreboard!).
    // Only render in OnRenderEndFrame when the Home customizer drawer is open so it stays on top.
    if (!ConfigMenu::Instance().IsOpen()) return;

    int w = static_cast<int>(metaRenderer_->GetSwapChainWidth());
    int h = static_cast<int>(metaRenderer_->GetSwapChainHeight());
    if (w <= 0 || h <= 0) return;

    metaRenderer_->PushFrameBuffer();
    GLuint blurTex = IsPluginEnabled() ? CaptureBlurredBackdrop() : 0;
    FBO_Container_t* finalFbo = metaRenderer_->GetFinalBufferFBO();
    if (finalFbo) {
        metaRenderer_->BindFrameBuffer(finalFbo);
    }
    RenderFrame(w, h, blurTex);
    metaRenderer_->PopFrameBuffer();
}

void UiHost::RenderInHudRedraw() {
    if (!IsHudVisibleNow()) return;

    if (usingMetaRenderer_ && metaRenderer_) {
        if (ConfigMenu::Instance().IsOpen()) return; // Drawn on top in OnRenderEndFrame
        int w = static_cast<int>(metaRenderer_->GetSwapChainWidth());
        int h = static_cast<int>(metaRenderer_->GetSwapChainHeight());
        if (w <= 0 || h <= 0) return;

        metaRenderer_->PushFrameBuffer();
        GLuint blurTex = IsPluginEnabled() ? CaptureBlurredBackdrop() : 0;
        FBO_Container_t* finalFbo = metaRenderer_->GetFinalBufferFBO();
        if (finalFbo) {
            metaRenderer_->BindFrameBuffer(finalFbo);
        }
        RenderFrame(w, h, blurTex);
        metaRenderer_->PopFrameBuffer();
        return;
    }

    auto& state = GetHudState();
    RenderFrame(state.screenWidth, state.screenHeight, 0);
}

void UiHost::SyncModelAndMotion() {
    const auto& s = GetHudState();

    auto setVar = [&](auto& dst, const auto& val, const char* name) {
        if (dst != val) {
            dst = val;
            if (modelHandle_) modelHandle_.DirtyVariable(name);
        }
    };
    auto setFloat = [&](float& dst, float val, const char* name, float eps = 0.05f) {
        if (std::fabs(dst - val) > eps) {
            dst = val;
            if (modelHandle_) modelHandle_.DirtyVariable(name);
        }
    };
    auto setSlot = [&](TacSlotVm& dst, const TacSlotVm& val, const char* name) {
        if (dst.tag != val.tag || dst.value != val.value || dst.accent != val.accent) {
            dst = val;
            if (modelHandle_) modelHandle_.DirtyVariable(name);
        }
    };

    // Smooth FPS estimate for optional "fps" custom slot
    float instFps = (s.deltaTime > 0.0005f) ? (1.0f / s.deltaTime) : 60.0f;
    smoothFps_ += (std::clamp(instFps, 1.0f, 999.0f) - smoothFps_) * std::clamp(s.deltaTime * 6.0f, 0.0f, 1.0f);

    const int baseHp = GetBaseMaxHealth();
    const int baseArmor = GetBaseMaxArmor();

    // --- Health: 0..baseHp orange, >baseHp green over-health extension ---
    int hp = (std::max)(0, s.health);
    if (prevVitalsHealth_ >= 0 && hp != prevVitalsHealth_) {
        hpFlashAt_ = s.elapsedTime;
        hpFlashDir_ = (hp < prevVitalsHealth_) ? -1 : 1;
    }
    prevVitalsHealth_ = hp;
    float trailHp = (std::max)(static_cast<float>(hp), s.trailingHealth);
    const bool isCritHp = (hp > 0 && hp * 100 <= baseHp * 25);
    const bool isWarnHp = (hp > 0 && !isCritHp && hp * 100 <= baseHp * 50);
    setVar(dmWarnHealth_, isWarnHp, "warn_health");
    setVar(dmLowHealth_, isCritHp, "low_health");
    setVar(dmHasOverHealth_, (hp > baseHp), "has_over_health");

    if (dmHasOverHealth_) {
        float denom = (std::max)(static_cast<float>(hp), trailHp);
        setFloat(dmHealthPct_, std::clamp(static_cast<float>(baseHp) * 100.0f / denom, 0.0f, 100.0f), "health_pct");
        setFloat(dmOverHealthPct_, std::clamp(static_cast<float>(hp - baseHp) * 100.0f / denom, 0.0f, 100.0f), "over_health_pct");
        setFloat(dmTrailPct_, std::clamp(trailHp * 100.0f / denom, 0.0f, 100.0f), "trail_pct");
        setVar(dmOverHealthText_, "+" + std::to_string(hp - baseHp), "over_health_text");
    } else {
        float denom = static_cast<float>(baseHp);
        setFloat(dmHealthPct_, std::clamp(static_cast<float>(hp) * 100.0f / denom, 0.0f, 100.0f), "health_pct");
        setFloat(dmOverHealthPct_, 0.0f, "over_health_pct");
        setFloat(dmTrailPct_, std::clamp(trailHp * 100.0f / denom, 0.0f, 100.0f), "trail_pct");
        setVar(dmOverHealthText_, std::string(), "over_health_text");
    }

    // --- Armor: 10 white base segments + dynamically compressed blue barcode bonus segments ---
    int ap = (std::max)(0, s.armor);
    if (prevVitalsArmor_ >= 0 && ap != prevVitalsArmor_) {
        apFlashAt_ = s.elapsedTime;
        apFlashDir_ = (ap < prevVitalsArmor_) ? -1 : 1;
    }
    if (prevVitalsArmor_ > 0 && ap == 0) {
        armorBreakFlashAt_ = s.elapsedTime;
    }
    prevVitalsArmor_ = ap;
    setVar(dmHasArmor_, (ap > 0), "has_armor");
    setVar(dmHasOverArmor_, (ap > baseArmor), "has_over_armor");
    setVar(dmOverArmorText_, dmHasOverArmor_ ? ("+" + std::to_string(ap - baseArmor)) : std::string(), "over_armor_text");
    UpdateArmorBarDom(ap, s.trailingArmor, baseArmor);
    UpdateHevHazardsDom();
    UpdateEccoBadgesDom();

    // --- Primary & secondary ammo change tracking (micro-pulse on fire & reload/refill) ---
    const bool sameWeapon = (s.hasActiveWeapon && s.weaponId == prevVitalsWeaponId_);
    const bool hasClip = s.hasActiveWeapon && (s.clip >= 0);
    const bool hasPrimaryPool = s.hasActiveWeapon && (s.ammoType >= 0);
    const int curPrimaryVal = hasClip ? s.clip : (hasPrimaryPool ? (std::max)(0, s.reserveAmmo) : -1);
    if (sameWeapon && curPrimaryVal >= 0 && prevVitalsClip_ >= 0 && curPrimaryVal != prevVitalsClip_) {
        ammoPulseAt_ = s.elapsedTime;
        ammoPulseIsReload_ = (curPrimaryVal > prevVitalsClip_);
    } else if (!sameWeapon) {
        ammoPulseAt_ = -100.0;
        ammoPulseIsReload_ = false;
    }

    const bool hasClip2 = (s.clip2 >= 0);
    const bool hasAmmo2 = (s.ammo2Type >= 0);
    const int curAltVal = hasClip2 ? (std::max)(0, s.clip2) : (hasAmmo2 ? (std::max)(0, s.reserveAmmo2) : -1);
    if (sameWeapon && curAltVal >= 0 && prevVitalsAlt_ >= 0 && curAltVal != prevVitalsAlt_) {
        altPulseAt_ = s.elapsedTime;
        altPulseIsReload_ = (curAltVal > prevVitalsAlt_);
    } else if (!sameWeapon) {
        altPulseAt_ = -100.0;
        altPulseIsReload_ = false;
    }

    prevVitalsWeaponId_ = s.hasActiveWeapon ? s.weaponId : -1;
    prevVitalsClip_ = curPrimaryVal;
    prevVitalsAlt_ = curAltVal;

    setVar(dmWeaponName_, s.weaponName.empty() ? std::string("READY") : s.weaponName, "weapon_name");
    if (hasClip) {
        setVar(dmClipText_, std::to_string(s.clip), "clip_text");
        setVar(dmReserveText_, std::to_string((std::max)(0, s.reserveAmmo)), "reserve_text");
        if (s.maxClip > 0) {
            setFloat(dmClipPct_, std::clamp(static_cast<float>(s.clip) * 100.0f / static_cast<float>(s.maxClip), 0.0f, 100.0f), "clip_pct");
            setVar(dmLowAmmo_, (s.clip * 4 <= s.maxClip), "low_ammo");
        } else {
            setFloat(dmClipPct_, (s.clip > 0) ? 100.0f : 0.0f, "clip_pct");
            setVar(dmLowAmmo_, (s.clip == 0), "low_ammo");
        }
    } else if (hasPrimaryPool) {
        setVar(dmClipText_, std::to_string((std::max)(0, s.reserveAmmo)), "clip_text");
        setVar(dmReserveText_, std::string(), "reserve_text");
        setFloat(dmClipPct_, (s.reserveAmmo > 0) ? 100.0f : 0.0f, "clip_pct");
        setVar(dmLowAmmo_, (s.reserveAmmo == 0), "low_ammo");
    } else {
        setVar(dmClipText_, std::string("--"), "clip_text");
        setVar(dmReserveText_, std::string("MELEE"), "reserve_text");
        setFloat(dmClipPct_, 100.0f, "clip_pct");
        setVar(dmLowAmmo_, false, "low_ammo");
    }

    // --- Secondary / alt ammo (supports clip2 + reserveAmmo2 dual display like primary ammo!) ---
    setVar(dmHasAltAmmo_, (hasClip2 || hasAmmo2), "has_alt_ammo");
    setVar(dmHasAltReserve_, (hasClip2 && hasAmmo2), "has_alt_reserve");
    if (hasClip2) {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%02d", (std::max)(0, s.clip2));
        setVar(dmAltText_, std::string(buf), "alt_text");
        setVar(dmAltReserveText_, hasAmmo2 ? std::to_string((std::max)(0, s.reserveAmmo2)) : std::string(), "alt_reserve_text");
    } else if (hasAmmo2) {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%02d", (std::max)(0, s.reserveAmmo2));
        setVar(dmAltText_, std::string(buf), "alt_text");
        setVar(dmAltReserveText_, std::string(), "alt_reserve_text");
    } else {
        setVar(dmAltText_, std::string("--"), "alt_text");
        setVar(dmAltReserveText_, std::string(), "alt_reserve_text");
    }

    // --- Embedded Weapon Tile Firemode Indicator (CustSpr firemodes.spr, persists for active weapon) ---
    const bool fmMatch = s.firemode.active && s.hasActiveWeapon &&
                         (s.firemode.weaponId == s.weaponId || s.firemode.weaponId == 0);
    setVar(dmHasFiremode_, fmMatch, "has_firemode");
    if (fmMatch) {
        if (s.firemode.frame == 1) {
            setVar(dmFiremodePips_, 2, "firemode_pips");
            setVar(dmFiremodeLabel_, std::string("BST"), "firemode_label");
        } else if (s.firemode.frame == 2) {
            setVar(dmFiremodePips_, 1, "firemode_pips");
            setVar(dmFiremodeLabel_, std::string("SEMI"), "firemode_label");
        } else {
            setVar(dmFiremodePips_, 3, "firemode_pips");
            setVar(dmFiremodeLabel_, std::string("AUTO"), "firemode_label");
        }
        setVar(dmFiremodeFlash_, (s.elapsedTime - s.firemode.updatedAt) <= 1.25, "firemode_flash");
    } else {
        setVar(dmFiremodeFlash_, false, "firemode_flash");
    }

    // --- User-customizable 2x2 right-side tactical slots (sdiv_slots "hp,ap,fl,spd") ---
    setVar(dmFlashlightOn_, s.flashlightOn, "flashlight_on");
    auto slotKeys = ParseSlotKeys(GetSlotsConfig());
    bool eccoInSlot = false;
    for (int i = 0; i < 4; ++i) {
        if (slotKeys[static_cast<size_t>(i)] == "ecco") eccoInSlot = true;
    }
    TacSlotVm ns0{}, ns1{}, ns2{}, ns3{};
    PopulateCustomSlot(ns0, slotKeys[0], hp, baseHp, ap, baseArmor);
    PopulateCustomSlot(ns1, slotKeys[1], hp, baseHp, ap, baseArmor);
    PopulateCustomSlot(ns2, slotKeys[2], hp, baseHp, ap, baseArmor);
    PopulateCustomSlot(ns3, slotKeys[3], hp, baseHp, ap, baseArmor);
    setSlot(dmSlot0_, ns0, "slot0");
    setSlot(dmSlot1_, ns1, "slot1");
    setSlot(dmSlot2_, ns2, "slot2");
    setSlot(dmSlot3_, ns3, "slot3");
    UpdateVitalsCreditsDom(eccoInSlot);
    UpdateAmmoIconsDom();

    // --- 1P / 3P smooth anchor position, Chatbox rightward dodge & opposing 3D tilt ---
    float baseTargetX = s.isThirdPerson ? GetHud3pXPercent() : GetHud1pXPercent();
    float targetY = s.isThirdPerson ? GetHud3pYPercent() : GetHud1pYPercent();
    baseTargetX = std::clamp(baseTargetX, 2.0f, 88.0f);
    targetY = std::clamp(targetY, 5.0f, 88.0f);

    const bool wantChatDodge = (!s.isThirdPerson && baseTargetX < 48.0f && IsChatInputOpen());
    const float dodgeGoal = wantChatDodge ? 1.0f : 0.0f;
    chatDodgeBlend_ += (dodgeGoal - chatDodgeBlend_) * std::clamp(s.deltaTime * 12.0f, 0.0f, 1.0f);
    if (std::fabs(chatDodgeBlend_ - dodgeGoal) < 0.003f) chatDodgeBlend_ = dodgeGoal;
    const float dodgeEase = chatDodgeBlend_ * chatDodgeBlend_ * (3.0f - 2.0f * chatDodgeBlend_);

    float dodgeTargetX = (std::max)(baseTargetX, 51.0f);
    float targetX = baseTargetX + (dodgeTargetX - baseTargetX) * dodgeEase;

    if (!anchorInitialized_) {
        curAnchorX_ = targetX;
        curAnchorY_ = targetY;
        anchorInitialized_ = true;
    } else {
        float lerp = std::clamp(s.deltaTime * 11.5f, 0.0f, 1.0f);
        curAnchorX_ += (targetX - curAnchorX_) * lerp;
        curAnchorY_ += (targetY - curAnchorY_) * lerp;
        if (std::fabs(curAnchorX_ - targetX) < 0.005f) curAnchorX_ = targetX;
        if (std::fabs(curAnchorY_ - targetY) < 0.005f) curAnchorY_ = targetY;
    }

    // Smooth step-in appear when returning from ESC / map load
    if (!wasHudVisible_) {
        wasHudVisible_ = true;
        vitalsAppear_ = 0.0f;
    }
    vitalsAppear_ = (std::min)(1.0f, vitalsAppear_ + std::clamp(s.deltaTime, 0.001f, 0.05f) * 5.2f);
    float invApp = 1.0f - vitalsAppear_;
    float appEase = 1.0f - invApp * invApp * invApp;
    if (vitalsDoc_) {
        if (Rml::Element* anchorEl = vitalsDoc_->GetElementById("hud-anchor")) {
            char opBuf[24];
            std::snprintf(opBuf, sizeof(opBuf), "%.2f", appEase);
            SetPropCached(anchorEl, "anch.o", "opacity", opBuf);
        }

        // Tactile ammo clip micro-pulse + auto font-size classes for long counts (e.g. 10000+)
        if (Rml::Element* clipEl = vitalsDoc_->GetElementById("ammo-clip-el")) {
            const size_t clipLen = dmClipText_.size();
            clipEl->SetClass("sz-4", clipLen == 4);
            clipEl->SetClass("sz-5", clipLen == 5);
            clipEl->SetClass("sz-6", clipLen >= 6);

            const float dur = ammoPulseIsReload_ ? 0.18f : 0.09f;
            const float pAge = static_cast<float>(s.elapsedTime - ammoPulseAt_);
            const bool finishFlash = (s.reloadFinishFlash > 0.05f);
            if ((pAge >= 0.0f && pAge < dur) || finishFlash) {
                float bump = 0.0f;
                if (pAge >= 0.0f && pAge < dur) {
                    const float pt = pAge / dur;
                    const float decay = (1.0f - pt) * (1.0f - pt);
                    bump = (ammoPulseIsReload_ ? 0.12f : 0.085f) * decay;
                }
                if (finishFlash) {
                    bump = (std::max)(bump, 0.11f * s.reloadFinishFlash);
                }
                char scBuf[32];
                std::snprintf(scBuf, sizeof(scBuf), "scale(%.3f)", 1.0f + bump);
                SetPropCached(clipEl, "clip.tf", "transform", scBuf);
                clipEl->SetClass("reload-pop", ammoPulseIsReload_ || finishFlash);
            } else {
                SetPropCached(clipEl, "clip.tf", "transform", "none");
                clipEl->SetClass("reload-pop", false);
            }
        }
        if (Rml::Element* resEl = vitalsDoc_->GetElementById("ammo-reserve-el")) {
            const size_t resLen = dmReserveText_.size();
            resEl->SetClass("sz-5", resLen == 5);
            resEl->SetClass("sz-6", resLen >= 6);
        }

        // Tactile alt-ammo micro-pulse (fire / reload-refill) + auto font-size classes
        if (Rml::Element* altEl = vitalsDoc_->GetElementById("alt-value-el")) {
            const size_t altLen = dmAltText_.size();
            altEl->SetClass("sz-3", altLen == 3);
            altEl->SetClass("sz-4", altLen == 4);
            altEl->SetClass("sz-5", altLen >= 5);

            const float dur = altPulseIsReload_ ? 0.18f : 0.09f;
            const float pAge = static_cast<float>(s.elapsedTime - altPulseAt_);
            if (pAge >= 0.0f && pAge < dur) {
                const float pt = pAge / dur;
                const float decay = (1.0f - pt) * (1.0f - pt);
                const float bump = (altPulseIsReload_ ? 0.14f : 0.10f) * decay;
                char scBuf[32];
                std::snprintf(scBuf, sizeof(scBuf), "scale(%.3f)", 1.0f + bump);
                SetPropCached(altEl, "alt.tf", "transform", scBuf);
                altEl->SetClass("reload-pop", altPulseIsReload_);
            } else {
                SetPropCached(altEl, "alt.tf", "transform", "none");
                altEl->SetClass("reload-pop", false);
            }
        }
        if (Rml::Element* altResEl = vitalsDoc_->GetElementById("alt-reserve-el")) {
            altResEl->SetClass("sz-5", dmAltReserveText_.size() >= 5);
        }

        // Low-ammo magazine gauge pulse & reload-finish bright flash
        if (Rml::Element* mgEl = vitalsDoc_->GetElementById("mag-gauge-fill")) {
            const bool finishFlash = (s.reloadFinishFlash > 0.08f);
            mgEl->SetClass("reload-flash", finishFlash);
            float mgOp = 1.0f;
            if (!finishFlash && dmLowAmmo_) {
                mgOp = 0.48f + 0.52f * (0.5f + 0.5f * std::sin(static_cast<float>(s.elapsedTime) * 7.2f));
            }
            char mOp[16];
            std::snprintf(mOp, sizeof(mOp), "%.2f", mgOp);
            SetPropCached(mgEl, "mg.o", "opacity", mOp);
        }

        // Restrained Division 2 two-tier low-HP breathing edge (<=50% gentle amber, <=25% accelerated red) / armor-break cyan flash
        if (Rml::Element* edgeEl = vitalsDoc_->GetElementById("vitals-alert-edge")) {
            const float brkAge = static_cast<float>(s.elapsedTime - armorBreakFlashAt_);
            const bool brkActive = (brkAge >= 0.0f && brkAge < 0.55f);
            float edgeOp = 0.0f;
            bool isShatter = false;
            bool isWarnEdge = false;
            if (brkActive) {
                const float bt = 1.0f - (brkAge / 0.55f);
                edgeOp = bt * bt * 0.95f;
                isShatter = true;
            }
            if (dmLowHealth_) {
                const float breath = 0.35f + 0.60f * (0.5f + 0.5f * std::sin(static_cast<float>(s.elapsedTime) * 6.4f));
                if (breath >= edgeOp) {
                    edgeOp = breath;
                    isShatter = false;
                    isWarnEdge = false;
                }
            } else if (dmWarnHealth_) {
                const float breath = 0.18f + 0.44f * (0.5f + 0.5f * std::sin(static_cast<float>(s.elapsedTime) * 3.1f));
                if (breath >= edgeOp) {
                    edgeOp = breath;
                    isShatter = false;
                    isWarnEdge = true;
                }
            }
            edgeEl->SetClass("shatter", isShatter);
            edgeEl->SetClass("warn", isWarnEdge);
            char eOp[20];
            std::snprintf(eOp, sizeof(eOp), "%.2f", edgeOp);
            SetPropCached(edgeEl, "vedge.o", "opacity", eOp);
        }

        // Reactive HP/AP tile background feedback (damage=red, heal=green, armor+=blue,
        // HP <= 50% gentle amber breathing, HP <= 25% accelerated critical red breathing!)
        static constexpr const char* kSlotCellIds[4] = {"slot-cell-0", "slot-cell-1", "slot-cell-2", "slot-cell-3"};
        static constexpr const char* kSlotBgKeys[4] = {"scell.bg.0", "scell.bg.1", "scell.bg.2", "scell.bg.3"};
        const double now = s.elapsedTime;
        for (int si = 0; si < 4; ++si) {
            const std::string& sk = slotKeys[si];
            if (Rml::Element* cellEl = vitalsDoc_->GetElementById(kSlotCellIds[si])) {
                int bgR = 0, bgG = 0, bgB = 0, bgA = 0;
                if (sk == "hp") {
                    // Base two-tier low-HP breathing (<= 50% gentle amber, <= 25% faster critical red)
                    if (hp > 0 && hp * 100 <= baseHp * 25) {
                        const float wave = 0.5f + 0.5f * std::sin(static_cast<float>(now) * 6.4f);
                        bgR = 255; bgG = 42; bgB = 36;
                        bgA = static_cast<int>(38.0f + wave * 90.0f);
                    } else if (hp > 0 && hp * 100 <= baseHp * 50) {
                        const float wave = 0.5f + 0.5f * std::sin(static_cast<float>(now) * 3.1f);
                        bgR = 255; bgG = 136; bgB = 24;
                        bgA = static_cast<int>(16.0f + wave * 52.0f);
                    }
                    // Transient HP delta flash (drop=red, gain=green) overrides while stronger
                    const float age = static_cast<float>(now - hpFlashAt_);
                    if (age >= 0.0f && age < 0.38f && hpFlashDir_ != 0) {
                        const float t = 1.0f - (age / 0.38f);
                        const float f = t * t;
                        const int fA = static_cast<int>(f * ((hpFlashDir_ < 0) ? 148.0f : 132.0f));
                        if (fA > bgA || hpFlashDir_ > 0) {
                            if (hpFlashDir_ < 0) { bgR = 255; bgG = 46; bgB = 40; bgA = fA; }
                            else                 { bgR = 48;  bgG = 232; bgB = 128; bgA = fA; }
                        }
                    }
                } else if (sk == "ap") {
                    const float age = static_cast<float>(now - apFlashAt_);
                    if (age >= 0.0f && age < 0.38f && apFlashDir_ != 0) {
                        const float t = 1.0f - (age / 0.38f);
                        const float f = t * t;
                        const int fA = static_cast<int>(f * ((apFlashDir_ < 0) ? 142.0f : 138.0f));
                        if (apFlashDir_ < 0) { bgR = 255; bgG = 46; bgB = 40; bgA = fA; }
                        else                 { bgR = 54;  bgG = 188; bgB = 255; bgA = fA; }
                    }
                }
                char bgBuf[40];
                if (bgA > 0) {
                    // Quantize alpha by 3 to avoid redundant paint dirties on imperceptible 1/255 changes
                    const int qA = (bgA / 3) * 3;
                    std::snprintf(bgBuf, sizeof(bgBuf), "rgba(%d, %d, %d, %d)", bgR, bgG, bgB, (std::max)(3, qA));
                } else {
                    std::snprintf(bgBuf, sizeof(bgBuf), "rgba(0, 0, 0, 0)");
                }
                SetPropCached(cellEl, kSlotBgKeys[si], "background-color", bgBuf);
            }
        }
    }

    char posBuf[32];
    std::snprintf(posBuf, sizeof(posBuf), "%.2f%%", curAnchorX_);
    setVar(dmAnchorLeft_, std::string(posBuf), "anchor_left");
    std::snprintf(posBuf, sizeof(posBuf), "%.2f%%", curAnchorY_);
    setVar(dmAnchorTop_, std::string(posBuf), "anchor_top");

    float scale = std::clamp(GetHudScale(), 0.5f, 2.0f);
    float tiltSign = s.isThirdPerson ? -1.0f : 1.0f;
    MotionPose pose = motion_.Update(s, GetTiltStrength(), GetSwayStrength(), tiltSign, GetGlitchStrength());
    float appearRiseY = (1.0f - appEase) * 14.0f;
    float chatTurnY = -6.5f * dodgeEase;
    char transformBuf[224];
    std::snprintf(transformBuf, sizeof(transformBuf),
                  "perspective(1050px) translate3d(%.1fpx, %.1fpx, 0px) rotateY(%.1fdeg) rotateX(%.1fdeg) scale(%.2f)",
                  pose.offsetX, pose.offsetY + appearRiseY, pose.rotYDeg + chatTurnY, pose.rotXDeg, scale);
    lastMainMotionTransform_ = transformBuf;
    setVar(dmMotionTransform_, lastMainMotionTransform_, "motion_transform");
}

void UiHost::RenderFrame(int width, int height, GLuint backdropBlurTex) {
    if (!IsHudVisibleNow()) return;

    const auto& state = GetHudState();
    if (width <= 0 || height <= 0) return;

    if (!EnsureRmlInitialized() || !context_ || !renderInterface_ || !renderInterface_->IsReady()) {
        return;
    }

    if (reloadPending_) {
        reloadPending_ = false;
        ReloadI18n();
        Rml::Factory::ClearStyleSheetCache();
        Rml::Factory::ClearTemplateCache();
        LoadDocuments();
    }

    // 1.5x HiDPI supersampling: FreeType rasterizes every glyph at 150% density ->
    // razor-sharp text up to 1.5x per-module scaling + trilinear mipmaps when downscaling!
    const int uiW = static_cast<int>(std::lround(static_cast<float>(width) * kUiSupersample));
    const int uiH = static_cast<int>(std::lround(static_cast<float>(height) * kUiSupersample));
    float dpRatio = std::clamp(static_cast<float>(height) / 1080.0f, 0.65f, 2.5f) * kUiSupersample;
    if (std::fabs(context_->GetDensityIndependentPixelRatio() - dpRatio) > 0.01f) {
        context_->SetDensityIndependentPixelRatio(dpRatio);
    }

    Rml::Vector2i curSize = context_->GetDimensions();
    if (curSize.x != uiW || curSize.y != uiH) {
        context_->SetDimensions(Rml::Vector2i(uiW, uiH));
    }

    const bool hudEnabled = IsPluginEnabled();
    const bool sbShowing = hudEnabled && ScoreboardTracker::Instance().IsVisible();
    // Hide combat vitals & reticle in spectator/dead/intermission/scoreboard mode unless dragging layout
    const bool hideForSpec = (IsHideSpecEnabled() && state.hideCombatHud && !ConfigMenu::Instance().IsDragMode()) || state.intermission;
    const bool hideForScoreboard = sbShowing && !ConfigMenu::Instance().IsDragMode();
    const bool showVitals = hudEnabled && IsVitalsEnabled() && !hideForSpec && !hideForScoreboard;

    // Project all 3D world entities using THIS frame's exact Renderer.dll gWorldToScreen matrix!
    if (hudEnabled) {
        WorldTracker::Instance().ProjectForRender(width, height);
        ScoreboardTracker::Instance().Update(state.elapsedTime, renderInterface_ ? &renderInterface_->GetGl() : nullptr);
    }

    bool docShownThisFrame = false;
    if (vitalsDoc_) {
        if (showVitals) {
            if (!vitalsDoc_->IsVisible()) {
                vitalsDoc_->Show();
                docShownThisFrame = true;
            }
            SyncModelAndMotion();
        } else {
            if (vitalsDoc_->IsVisible()) vitalsDoc_->Hide();
            wasHudVisible_ = false;
            vitalsAppear_ = 0.0f;
        }
    }

    if (overlayDoc_) {
        if (hudEnabled) {
            if (!overlayDoc_->IsVisible()) {
                overlayDoc_->Show();
                docShownThisFrame = true;
            }
            UpdateOverlayDom();
        } else {
            if (overlayDoc_->IsVisible()) overlayDoc_->Hide();
        }
    }

    UpdateWpnSelectorDoc(hudEnabled && !state.intermission && !hideForScoreboard, docShownThisFrame);

    // Keep Home customizer strictly on top of newly re-shown HUD documents (fixes click-lock bug!)
    if (docShownThisFrame && ConfigMenu::Instance().IsOpen() && menuDoc_) {
        menuDoc_->PullToFront();
    }

    ConfigMenu::Instance().UpdateAndSync(width, height, uiW, uiH);
    UpdateTextMenuMouse(uiW, uiH);
    UpdateChatDirectMouse(uiW, uiH);
    SyncCaptionModChatPanel(width, height);

    context_->Update();
    // Run Scoreboard pointer hit-test AFTER context_->Update() so freshly built rows/ctx boxes
    // ALWAYS have valid post-layout bounding boxes (zero 60Hz hover flicker & 100% crisp clicks!).
    UpdateScoreboardMouse(uiW, uiH);
    if (sbMouseActive_) {
        context_->Update();
    }
    ConfigMenu::Instance().PostContextUpdate();

    // Reuse already-loaded GL function table (eliminates 40x wglGetProcAddress calls every frame!)
    gl::StateGuard stateGuard(renderInterface_->GetGl());

    if (hudEnabled && !state.intermission && !hideForScoreboard && worldHudRenderer_) {
        worldHudRenderer_->Render(width, height);
    }
    if (hudEnabled && !state.intermission && !hideForScoreboard && minimapRenderer_ && IsMinimapEnabled()) {
        minimapRenderer_->Render(width, height);
    }

    renderInterface_->BeginFrame(width, height, uiW, uiH, backdropBlurTex);
    context_->Render();
    renderInterface_->EndFrame();

    if (hudEnabled && !hideForSpec && !hideForScoreboard && tacticalOverlay_) {
        tacticalOverlay_->Render(width, height, state);
    }
}

} // namespace sdiv
