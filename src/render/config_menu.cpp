#include "render/config_menu.h"
#include "adapters/server_bridge.h"
#include "adapters/system_ui_router.h"
#include "core/cvars.h"
#include "core/i18n.h"
#include "core/plugin.h"
#include "data/usermsg_hook.h"
#include "render/ui_host.h"

#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/Event.h>
#include <Interface/VGUI/ISurface.h>
#include <keydefs.h>
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace sdiv {

namespace {

// Dynamic SDL2 helpers (Sven Co-op links SDL2.dll; resolve per-call so module reloads are safe)
int SdlGetRelativeMouseMode() {
    using Fn = int(__cdecl*)();
    if (HMODULE sdl = GetModuleHandleA("SDL2.dll")) {
        if (auto fn = reinterpret_cast<Fn>(GetProcAddress(sdl, "SDL_GetRelativeMouseMode"))) {
            return fn();
        }
    }
    return 0;
}

void SdlSetRelativeMouseMode(int enabled) {
    using Fn = int(__cdecl*)(int);
    if (HMODULE sdl = GetModuleHandleA("SDL2.dll")) {
        if (auto fn = reinterpret_cast<Fn>(GetProcAddress(sdl, "SDL_SetRelativeMouseMode"))) {
            fn(enabled);
        }
    }
}

void SdlShowCursor(int toggle) {
    using Fn = int(__cdecl*)(int);
    if (HMODULE sdl = GetModuleHandleA("SDL2.dll")) {
        if (auto fn = reinterpret_cast<Fn>(GetProcAddress(sdl, "SDL_ShowCursor"))) {
            fn(toggle);
        }
    }
}

std::string EscapeMenuRml(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (char c : raw) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '"') out += "&quot;";
        else out.push_back(c);
    }
    return out;
}

void PopLastUtf8Char(std::string& s) {
    while (!s.empty()) {
        unsigned char c = static_cast<unsigned char>(s.back());
        s.pop_back();
        if ((c & 0xC0) != 0x80) break; // Stopped at UTF-8 lead byte or ASCII
    }
}

std::string ReadClipboardUtf8() {
    std::string out;
    if (!OpenClipboard(nullptr)) return out;
    if (HANDLE hData = GetClipboardData(CF_UNICODETEXT)) {
        if (const wchar_t* wText = static_cast<const wchar_t*>(GlobalLock(hData))) {
            int len = WideCharToMultiByte(CP_UTF8, 0, wText, -1, nullptr, 0, nullptr, nullptr);
            if (len > 1) {
                out.resize(static_cast<size_t>(len - 1));
                WideCharToMultiByte(CP_UTF8, 0, wText, -1, out.data(), len, nullptr, nullptr);
            }
            GlobalUnlock(hData);
        }
    }
    CloseClipboard();
    return out;
}

char MapKeynumToPrintableAscii(int keynum, bool shiftDown) {
    if (keynum >= 'a' && keynum <= 'z') {
        return shiftDown ? static_cast<char>(keynum - 'a' + 'A') : static_cast<char>(keynum);
    }
    if (keynum >= 'A' && keynum <= 'Z') {
        return shiftDown ? static_cast<char>(keynum) : static_cast<char>(keynum - 'A' + 'a');
    }
    if (keynum == ' ') return ' ';
    if (keynum >= '0' && keynum <= '9') {
        static constexpr const char* kShiftDigits = ")!@#$%^&*(";
        return shiftDown ? kShiftDigits[keynum - '0'] : static_cast<char>(keynum);
    }
    if (keynum == '-') return shiftDown ? '_' : '-';
    if (keynum == '_') return '_';
    if (keynum == '.') return '.';
    if (keynum == '/') return '/';
    if (keynum == '+') return '+';
    if (keynum == '=') return shiftDown ? '+' : '=';
    return 0;
}

void SdlDrainRelativeMotion() {
    using Fn = unsigned int(__cdecl*)(int*, int*);
    if (HMODULE sdl = GetModuleHandleA("SDL2.dll")) {
        if (auto fn = reinterpret_cast<Fn>(GetProcAddress(sdl, "SDL_GetRelativeMouseState"))) {
            int dx = 0, dy = 0;
            fn(&dx, &dy);
        }
    }
}

vgui::ISurface* GetVguiSurface() {
    if (HMODULE hHw = GetModuleHandleA("hw.dll")) {
        if (CreateInterfaceFn factory = Sys_GetFactory(reinterpret_cast<HINTERFACEMODULE>(hHw))) {
            return static_cast<vgui::ISurface*>(factory(VGUI_SURFACE_INTERFACE_VERSION, nullptr));
        }
    }
    return nullptr;
}

float EaseOutCubic(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    float inv = 1.0f - t;
    return 1.0f - inv * inv * inv;
}

constexpr const char* kSlotCycle[] = {"hp", "ap", "fl", "spd", "ping", "time", "mapt", "fps", "wpn", "ecco", "none"};
constexpr int kSlotCycleCount = static_cast<int>(sizeof(kSlotCycle) / sizeof(kSlotCycle[0]));

std::string SlotDisplayLabel(const std::string& key) {
    if (key == "hp") return TrStr("slot.hp", "HP \xE7\x94\x9F\xE5\x91\xBD");
    if (key == "ap") return TrStr("slot.ap", "AP \xE6\x8A\xA4\xE7\x94\xB2");
    if (key == "fl") return TrStr("slot.fl", "FL \xE6\x89\x8B\xE7\x94\xB5");
    if (key == "spd") return TrStr("slot.spd", "SPD \xE9\x80\x9F\xE5\xBA\xA6");
    if (key == "ping") return TrStr("slot.ping", "PNG \xE5\xBB\xB6\xE8\xBF\x9F");
    if (key == "time") return TrStr("slot.time", "CLK \xE6\x97\xB6\xE9\x97\xB4");
    if (key == "mapt") return TrStr("slot.mapt", "MAP \xE5\x89\xA9\xE4\xBD\x99");
    if (key == "wpn") return TrStr("slot.wpn", "WPN \xE6\xAD\xA6\xE5\x99\xA8");
    if (key == "fps") return TrStr("slot.fps", "FPS \xE5\xB8\xA7\xE7\x8E\x87");
    if (key == "ecco") return TrStr("slot.ecco", "$ \xE9\x87\x91\xE9\x92\xB1");
    return TrStr("slot.none", "\xE7\xA9\xBA\xE7\xBD\xAE");
}

std::vector<std::string> SplitStr(const std::string& s, char d) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos <= s.size()) {
        size_t next = s.find(d, pos);
        if (next == std::string::npos) {
            out.push_back(s.substr(pos));
            break;
        }
        out.push_back(s.substr(pos, next - pos));
        pos = next + 1;
    }
    return out;
}

std::string MakeToggleRow(const char* cvarName, const char* label, bool on) {
    std::string s = "<div class=\"cfg-row\" data-act=\"tog:";
    s += cvarName;
    s += "\"><span class=\"cfg-label\">";
    s += label;
    s += "</span><span class=\"cfg-pill ";
    s += on ? "on\">ON" : "off\">OFF";
    s += "</span></div>";
    return s;
}

std::string MakeSliderRow(const char* cvarName, const char* label,
                          float val, float minV, float maxV, float step,
                          const char* fmt) {
    char valBuf[32], pctBuf[24], stepBuf[32], minBuf[24], maxBuf[24];
    std::snprintf(valBuf, sizeof(valBuf), fmt, val);
    float pct = std::clamp((val - minV) / (std::max)(0.0001f, maxV - minV), 0.0f, 1.0f) * 100.0f;
    std::snprintf(pctBuf, sizeof(pctBuf), "%.1f%%", pct);
    std::snprintf(stepBuf, sizeof(stepBuf), "%.3f", step);
    std::snprintf(minBuf, sizeof(minBuf), "%.3f", minV);
    std::snprintf(maxBuf, sizeof(maxBuf), "%.3f", maxV);

    std::string s = "<div class=\"cfg-slider-block\"><div class=\"cfg-slider-head\">";
    s += "<span class=\"cfg-label\">";
    s += label;
    s += "</span><span class=\"cfg-val\" id=\"sl-val-";
    s += cvarName;
    s += "\">";
    s += valBuf;
    s += "</span></div><div class=\"cfg-slider-ctrl\">";
    s += "<div class=\"cfg-step-btn\" data-act=\"adj:";
    s += cvarName;
    s += ":-";
    s += stepBuf;
    s += ":";
    s += minBuf;
    s += ":";
    s += maxBuf;
    s += "\">-</div>";
    s += "<div class=\"cfg-bar-track\" data-act=\"bar:";
    s += cvarName;
    s += ":";
    s += minBuf;
    s += ":";
    s += maxBuf;
    s += ":";
    s += stepBuf;
    s += ":";
    s += fmt;
    s += "\"><div class=\"cfg-bar-fill\" id=\"sl-fill-";
    s += cvarName;
    s += "\" style=\"width: ";
    s += pctBuf;
    s += ";\"></div></div>";
    s += "<div class=\"cfg-step-btn\" data-act=\"adj:";
    s += cvarName;
    s += ":";
    s += stepBuf;
    s += ":";
    s += minBuf;
    s += ":";
    s += maxBuf;
    s += "\">+</div></div></div>";
    return s;
}

} // namespace

class ConfigMenu::MenuClickListener final : public Rml::EventListener {
public:
    explicit MenuClickListener(ConfigMenu& owner) : owner_(owner) {}

    void ProcessEvent(Rml::Event& event) override {
        const bool isMouseDown = (event.GetId() == Rml::EventId::Mousedown);
        if (isMouseDown && event.GetParameter<int>("button", 0) != 0) {
            return;
        }
        Rml::Element* el = event.GetTargetElement();
        for (int depth = 0; el && depth < 5; ++depth) {
            if (el->HasAttribute("data-act")) {
                std::string act = el->GetAttribute<Rml::String>("data-act", "");
                if (!act.empty()) {
                    // Only handle slider bar grabs on Mousedown; all other controls fire on Click
                    if (isMouseDown) {
                        if (act.rfind("bar:", 0) == 0) {
                            owner_.HandleAction(act, el, event, true);
                            event.StopPropagation();
                        }
                        return;
                    }
                    if (act.rfind("bar:", 0) == 0) {
                        return; // Already handled smoothly via Mousedown + continuous drag
                    }
                    owner_.HandleAction(act, el, event, false);
                    event.StopPropagation();
                    return;
                }
            }
            el = el->GetParentNode();
        }
    }

private:
    ConfigMenu& owner_;
};

ConfigMenu& ConfigMenu::Instance() {
    static ConfigMenu instance;
    return instance;
}

void ConfigMenu::AttachDocument(Rml::Context* ctx, Rml::ElementDocument* doc) {
    DetachDocument();
    context_ = ctx;
    doc_ = doc;
    lastTopRml_.clear();
    lastScrollRml_.clear();
    lastDragRml_.clear();
    lastRenderedTab_ = -1;
    lastAppliedDrawerAnim_ = -1.0f;
    lastAppliedToolbarAnim_ = -1.0f;
    lastAppliedTabAnim_ = -1.0f;
    lastCursorX_ = -9999;
    lastCursorY_ = -9999;
    lastCursorVis_ = -1;
    lastDragOvOp_ = -1;
    lastDtbLabel_.clear();
    lastDtbBridge_.clear();
    lastDtbExpand_.clear();
    lastDtbExit_.clear();
    lastDrawerHint_.clear();
    menuDirty_ = true;
    lastMenuSyncAt_ = -100.0;
    sliderDrag_ = ActiveSliderDrag{};
    hasPendingScrollRestore_ = false;
    if (doc_) {
        clickListener_ = std::make_unique<MenuClickListener>(*this);
        doc_->AddEventListener(Rml::EventId::Mousedown, clickListener_.get());
        doc_->AddEventListener(Rml::EventId::Click, clickListener_.get());
        if (isOpen_) doc_->Show();
        else doc_->Hide();
    }
}

void ConfigMenu::DetachDocument() {
    if (doc_ && clickListener_) {
        doc_->RemoveEventListener(Rml::EventId::Mousedown, clickListener_.get());
        doc_->RemoveEventListener(Rml::EventId::Click, clickListener_.get());
    }
    clickListener_.reset();
    doc_ = nullptr;
    context_ = nullptr;
    lastTopRml_.clear();
    lastScrollRml_.clear();
    lastDragRml_.clear();
    sliderDrag_ = ActiveSliderDrag{};
    hasPendingScrollRestore_ = false;
}

void ConfigMenu::Open() {
    if (isOpen_) return;
    isOpen_ = true;
    menuDirty_ = true;
    draggingId_.clear();
    sliderDrag_ = ActiveSliderDrag{};
    mouseBtnDown_[0] = false;
    mouseBtnDown_[1] = false;

    if (g_exportfuncs.IN_ClearStates) {
        g_exportfuncs.IN_ClearStates();
    }
    SdlDrainRelativeMotion();
    wasSdlRelative_ = SdlGetRelativeMouseMode();
    if (g_exportfuncs.IN_DeactivateMouse) {
        g_exportfuncs.IN_DeactivateMouse();
    }
    if (g_engfuncs.pfnSetMouseEnable) {
        g_engfuncs.pfnSetMouseEnable(0);
    }
    SdlSetRelativeMouseMode(0);
    SdlShowCursor(0); // We render our crisp holographic #shd-cursor
    ClipCursor(nullptr);
    if (auto* surf = GetVguiSurface()) {
        surf->UnlockCursor();
    }

    // Center OS cursor inside the game window so pointer starts predictably in view
    HWND hwnd = WindowFromDC(wglGetCurrentDC());
    if (!hwnd) hwnd = GetActiveWindow();
    if (hwnd) {
        RECT rc{};
        if (GetClientRect(hwnd, &rc)) {
            POINT c{ (rc.right - rc.left) / 2, (rc.bottom - rc.top) / 2 };
            ClientToScreen(hwnd, &c);
            SetCursorPos(c.x, c.y);
        }
    }

    if (doc_) {
        doc_->Show();
        doc_->PullToFront();
    }
    Log("Opened SvenDivision HUD Customizer (Home / ESC to close).\n");
}

void ConfigMenu::Close() {
    if (!isOpen_) return;
    isOpen_ = false;
    dragMode_ = false;
    drawerCollapsed_ = false;
    draggingId_.clear();
    sliderDrag_ = ActiveSliderDrag{};
    resetConfirmUntil_ = -100.0;
    editingPresetSlot_ = 0;
    editingPresetBuf_.clear();
    if (context_) {
        for (int b = 0; b < 2; ++b) {
            if (mouseBtnDown_[b]) {
                context_->ProcessMouseButtonUp(b, 0);
                mouseBtnDown_[b] = false;
            }
        }
        context_->ProcessMouseLeave();
    }

    // Immediately restore FPS mouse control & OS cursor visibility (so ESC GameUI cursor stays visible!)
    SdlShowCursor(1);
    if (g_engfuncs.pfnSetMouseEnable) {
        g_engfuncs.pfnSetMouseEnable(1);
    }
    if (wasSdlRelative_) {
        SdlSetRelativeMouseMode(1);
    }
    if (g_exportfuncs.IN_ActivateMouse) {
        g_exportfuncs.IN_ActivateMouse();
    }
    if (g_exportfuncs.IN_Accumulate) {
        g_exportfuncs.IN_Accumulate();
    }
    if (g_exportfuncs.IN_ClearStates) {
        g_exportfuncs.IN_ClearStates();
    }
    SdlDrainRelativeMotion();
}

void ConfigMenu::Toggle() {
    if (isOpen_) Close();
    else Open();
}

bool ConfigMenu::HandleKeyEvent(int down, int keynum) {
    // Global hotkey: Home toggles the customizer panel
    if (keynum == K_HOME) {
        if (down) Toggle();
        return true;
    }

    if (!isOpen_) {
        return false;
    }

    // Inline Preset Slot Renaming Keyboard Capture (supports ASCII typing, Backspace, Enter, ESC, and Ctrl+V UTF-8 paste!)
    if (editingPresetSlot_ >= 1 && editingPresetSlot_ <= 4) {
        if (keynum == K_MOUSE1) { HandleMouseButton(0, down != 0); return true; }
        if (keynum == K_MOUSE2) { HandleMouseButton(1, down != 0); return true; }
        if (!down) return true;

        if (keynum == K_ESCAPE) {
            editingPresetSlot_ = 0;
            editingPresetBuf_.clear();
            menuDirty_ = true;
            return true;
        }
        if (keynum == K_ENTER || keynum == K_KP_ENTER) {
            const int slot = editingPresetSlot_;
            SetUserPresetName(slot, editingPresetBuf_);
            editingPresetSlot_ = 0;
            editingPresetBuf_.clear();
            presetToast_ = TrStr("preset.renamed", "\xE5\xB7\xB2\xE9\x87\x8D\xE5\x91\xBD\xE5\x90\x8D\xE6\xA7\xBD\xE4\xBD\x8D") +
                           " #" + std::to_string(slot) + " -> " + GetUserPresetName(slot);
            presetToastUntil_ = GetHudState().elapsedTime + 2.8;
            menuDirty_ = true;
            return true;
        }
        if (keynum == K_BACKSPACE) {
            PopLastUtf8Char(editingPresetBuf_);
            menuDirty_ = true;
            return true;
        }
        const bool ctrlDown = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
        const bool shiftDown = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
        if (ctrlDown && (keynum == 'v' || keynum == 'V')) {
            std::string clip = ReadClipboardUtf8();
            for (char c : clip) {
                if (c == '\r' || c == '\n' || c == '=' || c == '[' || c == ']') continue;
                if (editingPresetBuf_.size() < 32) editingPresetBuf_.push_back(c);
            }
            menuDirty_ = true;
            return true;
        }
        if (!ctrlDown) {
            if (char ch = MapKeynumToPrintableAscii(keynum, shiftDown)) {
                if (editingPresetBuf_.size() < 32) {
                    editingPresetBuf_.push_back(ch);
                    menuDirty_ = true;
                }
            }
        }
        return true;
    }

    if (keynum == K_ESCAPE) {
        if (down) Close();
        return true;
    }

    if (keynum == K_MOUSE1) {
        HandleMouseButton(0, down != 0);
        return true;
    }
    if (keynum == K_MOUSE2) {
        HandleMouseButton(1, down != 0);
        return true;
    }
    if (keynum == K_MWHEELUP) {
        if (down) HandleMouseWheel(-1.5f);
        return true;
    }
    if (keynum == K_MWHEELDOWN) {
        if (down) HandleMouseWheel(1.5f);
        return true;
    }
    // Swallow mouse3 & weapon slot keys while customizing
    if (keynum == K_MOUSE3 || (keynum >= '0' && keynum <= '9')) {
        return true;
    }
    return false;
}

void ConfigMenu::HandleMouseState(int mstate) {
    if (!isOpen_) return;
    bool leftDown = (mstate & 1) != 0;
    bool rightDown = (mstate & 2) != 0;
    if (leftDown != mouseBtnDown_[0]) {
        HandleMouseButton(0, leftDown);
    }
    if (rightDown != mouseBtnDown_[1]) {
        HandleMouseButton(1, rightDown);
    }
}

void ConfigMenu::HandleMouseButton(int button, bool down) {
    if (!isOpen_ || button < 0 || button > 1) return;
    if (mouseBtnDown_[button] == down) return; // Deduplicate HUD_Key_Event + IN_MouseEvent
    mouseBtnDown_[button] = down;

    const float drawerEdgePx = (!drawerCollapsed_) ? (408.0f * lastUiDpi_) : -1.0f;
    const bool insideDrawer = (static_cast<float>(mouseX_) <= drawerEdgePx);
    const bool insideToolbar = (drawerCollapsed_ &&
                                mouseY_ <= static_cast<int>(64.0f * lastUiDpi_) &&
                                std::abs(mouseX_ - lastUiW_ / 2) <= static_cast<int>(350.0f * lastUiDpi_));

    if (button == 0) {
        if (down) {
            if (!insideDrawer && !insideToolbar && dragMode_) {
                // Hit-test free-drag HUD module handles in reverse order
                for (auto it = dragTargets_.rbegin(); it != dragTargets_.rend(); ++it) {
                    if (mouseX_ >= it->xPx && mouseX_ <= (it->xPx + it->wPx) &&
                        mouseY_ >= it->yPx && mouseY_ <= (it->yPx + it->hPx)) {
                        draggingId_ = it->id;
                        dragGrabOffX_ = static_cast<float>(mouseX_) - it->xPx;
                        dragGrabOffY_ = static_cast<float>(mouseY_) - it->yPx;
                        menuDirty_ = true;
                        return;
                    }
                }
            }
            if (context_) {
                context_->ProcessMouseMove(mouseX_, mouseY_, 0);
                context_->ProcessMouseButtonDown(0, 0);
            }
        } else {
            if (!draggingId_.empty()) {
                draggingId_.clear();
                snapGuideX_ = -1.0f;
                snapGuideY_ = -1.0f;
                menuDirty_ = true;
            }
            if (sliderDrag_.active) {
                sliderDrag_.active = false;
                // Force clean sync on next frame (preserving scrollTop) after finishing in-place drag
                lastScrollRml_.clear();
            }
            if (context_) {
                context_->ProcessMouseButtonUp(0, 0);
            }
        }
    } else if (button == 1 && context_) {
        if (down) context_->ProcessMouseButtonDown(1, 0);
        else context_->ProcessMouseButtonUp(1, 0);
    }
}

void ConfigMenu::HandleMouseWheel(float delta) {
    const float drawerEdgePx = (!drawerCollapsed_) ? (376.0f * lastUiDpi_) : -1.0f;
    const bool insideDrawer = (static_cast<float>(mouseX_) <= drawerEdgePx);

    // In Free-Drag mode, hovering over any orange/cyan module box & scrolling scales THAT module live!
    if (dragMode_ && !insideDrawer) {
        for (auto it = dragTargets_.rbegin(); it != dragTargets_.rend(); ++it) {
            if ((it->cvarScale || !it->widgetId.empty()) &&
                mouseX_ >= it->xPx && mouseX_ <= (it->xPx + it->wPx) &&
                mouseY_ >= it->yPx && mouseY_ <= (it->yPx + it->hPx)) {
                float step = (delta < 0.0f) ? 0.05f : -0.05f;
                if (!it->widgetId.empty()) {
                    float cur = ServerBridge::Instance().GetWidgetScale(it->widgetId);
                    float next = std::clamp(std::round((cur + step) * 20.0f) / 20.0f, 0.55f, 1.80f);
                    ServerBridge::Instance().SetWidgetScale(it->widgetId, next);
                } else {
                    float cur = g_engfuncs.pfnGetCvarFloat ? g_engfuncs.pfnGetCvarFloat(it->cvarScale) : 1.0f;
                    float next = std::clamp(std::round((cur + step) * 20.0f) / 20.0f, 0.60f, 1.55f);
                    SetCvarFloat(it->cvarScale, next);
                }
                menuDirty_ = true;
                return;
            }
        }
    }

    if (context_) {
        context_->ProcessMouseWheel(delta, 0);
    }
}

void ConfigMenu::CycleTacticalSlot(int slotIndex) {
    if (slotIndex < 0 || slotIndex > 3) return;
    auto parts = SplitStr(GetSlotsConfig(), ',');
    while (parts.size() < 4) parts.push_back("none");

    std::string cur = parts[static_cast<size_t>(slotIndex)];
    int foundIdx = 0;
    for (int i = 0; i < kSlotCycleCount; ++i) {
        if (cur == kSlotCycle[i]) {
            foundIdx = i;
            break;
        }
    }
    parts[static_cast<size_t>(slotIndex)] = kSlotCycle[(foundIdx + 1) % kSlotCycleCount];
    std::string joined = parts[0] + "," + parts[1] + "," + parts[2] + "," + parts[3];
    SetCvarString("sdiv_slots", joined.c_str());
}

void ConfigMenu::ApplySliderDragAtX(float mx) {
    if (!sliderDrag_.active || sliderDrag_.trackWidth <= 4.0f) return;
    float ratio = std::clamp((mx - sliderDrag_.trackLeft) / sliderDrag_.trackWidth, 0.0f, 1.0f);
    float rawVal = sliderDrag_.minV + ratio * (sliderDrag_.maxV - sliderDrag_.minV);
    float val = rawVal;
    if (sliderDrag_.step >= 0.99f) {
        val = std::round(rawVal);
    } else if (sliderDrag_.step > 0.001f) {
        val = std::round((rawVal - sliderDrag_.minV) / sliderDrag_.step) * sliderDrag_.step + sliderDrag_.minV;
    }
    val = std::clamp(val, sliderDrag_.minV, sliderDrag_.maxV);
    if (sliderDrag_.cvarName.rfind("wgt_sc_", 0) == 0) {
        ServerBridge::Instance().SetWidgetScale(sliderDrag_.cvarName.substr(7), val);
    } else {
        SetCvarFloat(sliderDrag_.cvarName.c_str(), val);
    }

    // Update fill bar & numeric label directly in-place (zero DOM rebuild, zero scroll jump, 60fps!)
    if (doc_) {
        float dispPct = std::clamp((val - sliderDrag_.minV) / (std::max)(0.0001f, sliderDrag_.maxV - sliderDrag_.minV),
                                   0.0f, 1.0f) * 100.0f;
        if (Rml::Element* fillEl = doc_->GetElementById("sl-fill-" + sliderDrag_.cvarName)) {
            char pctBuf[24];
            std::snprintf(pctBuf, sizeof(pctBuf), "%.1f%%", dispPct);
            fillEl->SetProperty("width", pctBuf);
        }
        if (Rml::Element* valEl = doc_->GetElementById("sl-val-" + sliderDrag_.cvarName)) {
            char valBuf[32];
            std::snprintf(valBuf, sizeof(valBuf), sliderDrag_.fmt.c_str(), val);
            valEl->SetInnerRML(valBuf);
        }
    }
}

void ConfigMenu::HandleAction(const std::string& act, Rml::Element* target, const Rml::Event& ev, bool isMouseDown) {
    menuDirty_ = true;
    if (act == "close") {
        Close();
        return;
    }
    if (act == "drag_toggle") {
        dragMode_ = !dragMode_;
        draggingId_.clear();
        sliderDrag_.active = false;
        if (dragMode_) {
            drawerCollapsed_ = true; // Auto-collapse left drawer so left-side HUDs are 100% uncovered!
            const bool hasBridgeWidgets =
                ServerBridge::Instance().IsConnected() && !ServerBridge::Instance().GetWidgets().empty();
            showBridgeDrag_ = hasBridgeWidgets;
            DispatchNativePreviewSamples();
        } else {
            drawerCollapsed_ = false;
            showBridgeDrag_ = false;
        }
        return;
    }
    if (act == "drag_bridge_toggle") {
        if (!ServerBridge::Instance().GetWidgets().empty()) {
            showBridgeDrag_ = !showBridgeDrag_;
        } else {
            showBridgeDrag_ = false;
        }
        return;
    }
    if (act == "drawer_expand") {
        // Re-expand drawer WITHOUT exiting Free-Drag Mode!
        drawerCollapsed_ = false;
        return;
    }
    if (act == "drawer_collapse") {
        // Collapse drawer WITHOUT changing Free-Drag Mode!
        drawerCollapsed_ = true;
        return;
    }
    if (act == "tab:combat") { activeTab_ = 0; sliderDrag_.active = false; resetConfirmUntil_ = -100.0; return; }
    if (act == "tab:system") { activeTab_ = 1; sliderDrag_.active = false; resetConfirmUntil_ = -100.0; return; }
    if (act == "tab:debug") { activeTab_ = 2; sliderDrag_.active = false; resetConfirmUntil_ = -100.0; return; }
    if (act == "tab:bridge") { activeTab_ = 3; sliderDrag_.active = false; resetConfirmUntil_ = -100.0; return; }
    if (act == "reset_all") {
        sliderDrag_.active = false;
        const double now = GetHudState().elapsedTime;
        if (resetConfirmUntil_ > now) {
            resetConfirmUntil_ = -100.0;
            ResetAllCvarsToDefault();
        } else {
            resetConfirmUntil_ = now + 3.5;
        }
        return;
    }

    auto parts = SplitStr(act, ':');
    if (parts.size() < 2) return;

    if (parts[0] == "tog") {
        const char* name = parts[1].c_str();
        float cur = g_engfuncs.pfnGetCvarFloat ? g_engfuncs.pfnGetCvarFloat(name) : 0.0f;
        SetCvarFloat(name, (cur != 0.0f) ? 0.0f : 1.0f);
        return;
    }

    if (parts[0] == "wgttog" && parts.size() >= 2) {
        const std::string& wid = parts[1];
        auto& br = ServerBridge::Instance();
        br.SetWidgetEnabled(wid, !br.IsWidgetEnabled(wid));
        return;
    }

    if (parts[0] == "wgtopt" && parts.size() >= 3) {
        const std::string& wid = parts[1];
        const std::string& optKey = parts[2];
        auto& br = ServerBridge::Instance();
        bool defV = true;
        if (const BridgeWidget* w = br.FindWidget(wid)) {
            for (const auto& o : w->options) {
                if (o.key == optKey) { defV = o.defaultVal; break; }
            }
        }
        br.SetWidgetOpt(wid, optKey, !br.GetWidgetOpt(wid, optKey, defV));
        return;
    }

    if (parts[0] == "wgtrst" && parts.size() >= 2) {
        ServerBridge::Instance().ResetWidgetPos(parts[1]);
        return;
    }

    if (parts[0] == "adj" && parts.size() >= 5) {
        const std::string& name = parts[1];
        float delta = static_cast<float>(std::atof(parts[2].c_str()));
        float minV = static_cast<float>(std::atof(parts[3].c_str()));
        float maxV = static_cast<float>(std::atof(parts[4].c_str()));
        if (name.rfind("wgt_sc_", 0) == 0) {
            std::string wid = name.substr(7);
            float cur = ServerBridge::Instance().GetWidgetScale(wid);
            ServerBridge::Instance().SetWidgetScale(wid, std::clamp(cur + delta, minV, maxV));
            return;
        }
        float cur = g_engfuncs.pfnGetCvarFloat ? g_engfuncs.pfnGetCvarFloat(name.c_str()) : minV;
        float next = std::clamp(cur + delta, minV, maxV);
        SetCvarFloat(name.c_str(), next);
        return;
    }

    if (parts[0] == "bar" && parts.size() >= 4 && target && isMouseDown) {
        sliderDrag_.active = true;
        sliderDrag_.cvarName = parts[1];
        sliderDrag_.minV = static_cast<float>(std::atof(parts[2].c_str()));
        sliderDrag_.maxV = static_cast<float>(std::atof(parts[3].c_str()));
        sliderDrag_.step = (parts.size() >= 5) ? static_cast<float>(std::atof(parts[4].c_str())) : 0.05f;
        sliderDrag_.fmt = (parts.size() >= 6) ? parts[5] : "%.2f";
        sliderDrag_.trackLeft = target->GetAbsoluteLeft();
        sliderDrag_.trackWidth = target->GetClientWidth();
        float mx = ev.GetParameter<float>("mouse_x", static_cast<float>(mouseX_));
        ApplySliderDragAtX(mx);
        return;
    }

    if (parts[0] == "tmode") {
        SetCvarFloat("sdiv_target_info", static_cast<float>(std::atoi(parts[1].c_str())));
        return;
    }

    if (parts[0] == "chattab") {
        SystemUiRouter::Instance().SetChatTab(std::atoi(parts[1].c_str()));
        UiHost::Instance().TriggerChatHistoryPeek(GetHudState().elapsedTime);
        return;
    }

    if (parts[0] == "set" && parts.size() >= 3) {
        SetCvarFloat(parts[1].c_str(), static_cast<float>(std::atof(parts[2].c_str())));
        return;
    }

    if (parts[0] == "slot") {
        CycleTacticalSlot(std::atoi(parts[1].c_str()));
        return;
    }

    if (parts[0] == "dbg") {
        const std::string& cmd = parts[1];
        if (cmd == "all") {
            DispatchBridgePreviewSamples();
            if (dragMode_) showBridgeDrag_ = true;
        }
        else if (cmd == "isac") TriggerSampleIsac();
        else if (cmd == "hitmark") GetHudState().TriggerHitmarker(true, true, false);
        else if (cmd == "world") TriggerSampleWorldDmg();
        else if (cmd == "widget") { TriggerSampleWidget(); if (dragMode_) showBridgeDrag_ = true; }
        else if (cmd == "notify") TriggerSampleNotify();
        else if (cmd == "center") TriggerSampleCenter();
        else if (cmd == "menu") TriggerSampleTextMenu();
        else if (cmd == "vote") TriggerSampleVote();
        else if (cmd == "chat") { TriggerSampleChat(); UiHost::Instance().TriggerChatHistoryPeek(GetHudState().elapsedTime); }
        else if (cmd == "scoreboard") TriggerSampleScoreboard();
        else if (cmd == "pickup") TriggerSamplePickup();
        else if (cmd == "hev") TriggerSampleHevHazard();
        else if (cmd == "dmg") TriggerSampleArmorBreak();
        else if (cmd == "grenade") TriggerSampleGrenade();
        else if (cmd == "vfx") TriggerSampleWorldVfx();
        else if (cmd == "reset_layout") ResetLayoutCvarsToDefault();
        else if (cmd == "reload") {
            UiHost::Instance().RequestReload();
        }
        return;
    }

    if (parts[0] == "preset" && parts.size() >= 2) {
        const double now = GetHudState().elapsedTime;
        if (parts[1] == "save" && parts.size() >= 3) {
            int slot = std::atoi(parts[2].c_str());
            if (SaveUserPreset(slot)) {
                presetToast_ = TrStr("preset.saved", "\xE5\xB7\xB2\xE4\xBF\x9D\xE5\xAD\x98\xE5\x88\xB0") + " [" + GetUserPresetName(slot) + "]";
                presetToastUntil_ = now + 2.6;
            }
        } else if (parts[1] == "load" && parts.size() >= 3) {
            int slot = std::atoi(parts[2].c_str());
            if (LoadUserPreset(slot)) {
                presetToast_ = TrStr("preset.loaded", "\xE5\xB7\xB2\xE8\xAF\xBB\xE5\x8F\x96") + " [" + GetUserPresetName(slot) + "]";
                presetToastUntil_ = now + 2.6;
            } else {
                presetToast_ = TrStr("preset.empty", "\xE8\xAF\xA5\xE6\xA7\xBD\xE4\xBD\x8D\xE5\xB0\x9A\xE6\x9C\xAA\xE4\xBF\x9D\xE5\xAD\x98");
                presetToastUntil_ = now + 2.4;
            }
        } else if (parts[1] == "rename" && parts.size() >= 3) {
            int slot = std::atoi(parts[2].c_str());
            if (slot >= 1 && slot <= 4) {
                editingPresetSlot_ = slot;
                editingPresetBuf_ = HasUserPreset(slot) ? GetUserPresetName(slot) : std::string();
            }
        } else if (parts[1] == "rename_ok") {
            if (editingPresetSlot_ >= 1 && editingPresetSlot_ <= 4) {
                int slot = editingPresetSlot_;
                SetUserPresetName(slot, editingPresetBuf_);
                editingPresetSlot_ = 0;
                editingPresetBuf_.clear();
                presetToast_ = TrStr("preset.renamed", "\xE5\xB7\xB2\xE9\x87\x8D\xE5\x91\xBD\xE5\x90\x8D\xE6\xA7\xBD\xE4\xBD\x8D") +
                               " #" + std::to_string(slot) + " -> " + GetUserPresetName(slot);
                presetToastUntil_ = now + 2.6;
            }
        } else if (parts[1] == "rename_cancel") {
            editingPresetSlot_ = 0;
            editingPresetBuf_.clear();
        }
        return;
    }
}

void ConfigMenu::BuildDragTargets(int uiWidth, int uiHeight, float uiDpi) {
    dragTargets_.clear();
    const auto& hud = GetHudState();
    const float w = static_cast<float>(uiWidth);
    const float h = static_cast<float>(uiHeight);

    // 1. Main Vitals HUD (1P or 3P based on current camera)
    {
        DragTarget t{};
        t.id = hud.isThirdPerson ? "vitals3p" : "vitals1p";
        t.label = hud.isThirdPerson
                      ? TrStr("drag.vitals3p", "\xE4\xB8\xBB HUD (3P \xE7\xAC\xAC\xE4\xB8\x89\xE4\xBA\xBA\xE7\xA7\xB0)")
                      : TrStr("drag.vitals1p", "\xE4\xB8\xBB HUD (1P \xE7\xAC\xAC\xE4\xB8\x80\xE4\xBA\xBA\xE7\xA7\xB0)");
        t.cvarX = hud.isThirdPerson ? "sdiv_hud_3p_x" : "sdiv_hud_1p_x";
        t.cvarY = hud.isThirdPerson ? "sdiv_hud_3p_y" : "sdiv_hud_1p_y";
        t.cvarScale = "sdiv_hud_scale";
        t.curScale = GetHudScale();
        t.wPx = 354.0f * t.curScale * uiDpi;
        t.hPx = 128.0f * t.curScale * uiDpi;
        t.xPx = (hud.isThirdPerson ? GetHud3pXPercent() : GetHud1pXPercent()) * 0.01f * w;
        t.yPx = (hud.isThirdPerson ? GetHud3pYPercent() : GetHud1pYPercent()) * 0.01f * h;
        t.anchorMode = 0;
        dragTargets_.push_back(t);
    }

    // 2a. Top-Left Circular Minimap (independent!)
    if (IsMinimapEnabled()) {
        DragTarget t{};
        t.id = "minimap";
        t.label = TrStr("drag.minimap", "\xE9\x9B\xB7\xE8\xBE\xBE\xE5\xB0\x8F\xE5\x9C\xB0\xE5\x9B\xBE");
        t.cvarX = "sdiv_minimap_x";
        t.cvarY = "sdiv_minimap_y";
        t.cvarScale = "sdiv_minimap_scale";
        t.curScale = GetMinimapScale();
        t.wPx = 148.0f * t.curScale * uiDpi;
        t.hPx = 148.0f * t.curScale * uiDpi;
        t.xPx = GetMinimapXPercent() * 0.01f * w;
        t.yPx = GetMinimapYPercent() * 0.01f * h;
        t.anchorMode = 0;
        dragTargets_.push_back(t);
    }

    // 2b. Top-Left Info & Notify Rail (Map Name / Objectives / HUD_PRINTNOTIFY - independently draggable!)
    {
        DragTarget t{};
        t.id = "rail";
        t.label = TrStr("drag.rail", "\xE5\xB7\xA6\xE4\xB8\x8A\xE4\xBF\xA1\xE6\x81\xAF\xE4\xB8\x8E\xE9\x80\x9A\xE7\x9F\xA5");
        t.cvarX = "sdiv_rail_x";
        t.cvarY = "sdiv_rail_y";
        t.cvarScale = "sdiv_rail_scale";
        t.curScale = GetRailScale();
        t.wPx = 336.0f * t.curScale * uiDpi;
        t.hPx = 138.0f * t.curScale * uiDpi;
        float autoOffsetPct = IsMinimapEnabled() ? (164.0f * GetMinimapScale() * uiDpi * 100.0f / w) : 0.0f;
        float rx = IsRailAutoX() ? std::clamp(GetMinimapXPercent() + autoOffsetPct, 0.5f, 80.0f) : GetRailXPercent();
        float ry = IsRailAutoX() ? GetMinimapYPercent() : GetRailYPercent();
        t.xPx = rx * 0.01f * w;
        t.yPx = ry * 0.01f * h;
        t.anchorMode = 0;
        dragTargets_.push_back(t);
    }

    const auto& bridge = ServerBridge::Instance();

    // 6. Bottom-Right Squad Roster
    {
        DragTarget t{};
        t.id = "squad";
        t.label = TrStr("drag.squad", "\xE9\x98\x9F\xE5\x8F\x8B\xE5\xB0\x8F\xE9\x98\x9F\xE6\xA0\x8F");
        t.cvarX = "sdiv_squad_x";
        t.cvarY = "sdiv_squad_y";
        t.cvarScale = "sdiv_squad_scale";
        t.curScale = GetSquadScale();
        t.wPx = 268.0f * t.curScale * uiDpi;
        t.hPx = 156.0f * t.curScale * uiDpi;
        t.xPx = GetSquadXPercent() * 0.01f * w - t.wPx;
        t.yPx = GetSquadYPercent() * 0.01f * h - t.hPx;
        t.anchorMode = 3; // right-bottom
        dragTargets_.push_back(t);
    }

    // 7. Native Weapon Card (Plan A: tightly wraps 282x72dp native card; hidden when a bridge weapon widget owns the slot!)
    bool hasBridgeWpnWidget = false;
    if (IsBridgeEnabled() && bridge.IsConnected()) {
        for (const auto& bw : bridge.GetWidgets()) {
            if (bw.hasWpnIcon && bridge.IsWidgetEnabled(bw.id)) {
                hasBridgeWpnWidget = true;
                break;
            }
        }
    }
    if (!hasBridgeWpnWidget) {
        const bool hasLegacyTelWpn = IsBridgeEnabled() && bridge.GetWeaponTelemetryPanel() != nullptr;
        DragTarget t{};
        t.id = "wpn";
        t.label = TrStr("drag.wpn", "\xE6\xAD\xA6\xE5\x99\xA8\xE8\xA3\x85\xE5\xA4\x87\xE5\x8D\xA1");
        t.cvarX = "sdiv_wpn_x";
        t.cvarY = "sdiv_wpn_y";
        t.cvarScale = "sdiv_wpn_scale";
        t.curScale = GetWpnScale();
        t.wPx = (hasLegacyTelWpn ? 356.0f : 282.0f) * t.curScale * uiDpi;
        t.hPx = (hasLegacyTelWpn ? 128.0f : 72.0f) * t.curScale * uiDpi;
        t.xPx = GetWpnXPercent() * 0.01f * w - t.wPx;
        t.yPx = GetWpnYPercent() * 0.01f * h;
        t.anchorMode = 2; // right-top
        dragTargets_.push_back(t);
    }

    // 8. Upper-Center CenterPrint Alert
    {
        DragTarget t{};
        t.id = "center";
        t.label = TrStr("drag.center", "\xE5\xB1\x85\xE4\xB8\xAD\xE6\x8F\x90\xE7\xA4\xBA (Center)");
        t.cvarX = "sdiv_center_x";
        t.cvarY = "sdiv_center_y";
        t.cvarScale = "sdiv_center_scale";
        t.curScale = GetCenterScale();
        t.wPx = 620.0f * t.curScale * uiDpi;
        t.hPx = 68.0f * t.curScale * uiDpi;
        t.xPx = GetCenterXPercent() * 0.01f * w - t.wPx * 0.5f;
        t.yPx = GetCenterYPercent() * 0.01f * h;
        t.anchorMode = 1; // center-top
        dragTargets_.push_back(t);
    }

    // 9. Mid-Left Interactive CTextMenu
    {
        DragTarget t{};
        t.id = "textmenu";
        t.label = TrStr("drag.textmenu", "\xE4\xBA\xA4\xE4\xBA\x92\xE8\x8F\x9C\xE5\x8D\x95 (CTextMenu)");
        t.cvarX = "sdiv_menu_x";
        t.cvarY = "sdiv_menu_y";
        t.cvarScale = "sdiv_menu_scale";
        t.curScale = GetTextMenuScale();
        t.wPx = 360.0f * t.curScale * uiDpi;
        t.hPx = 240.0f * t.curScale * uiDpi;
        t.xPx = GetTextMenuXPercent() * 0.01f * w;
        t.yPx = GetTextMenuYPercent() * 0.01f * h;
        t.anchorMode = 0; // left-top
        dragTargets_.push_back(t);
    }

    // 10. Bottom-Right Pickup Feed (Auto right-aligned when x >= 50%, left-aligned when x < 50%)
    {
        DragTarget t{};
        t.id = "pickup";
        t.label = TrStr("drag.pickup", "\xE6\x8B\xBE\xE5\x8F\x96\xE6\x8F\x90\xE7\xA4\xBA (Pickup)");
        t.cvarX = "sdiv_pickup_x";
        t.cvarY = "sdiv_pickup_y";
        t.cvarScale = "sdiv_pickup_scale";
        t.curScale = GetPickupScale();
        t.wPx = 264.0f * t.curScale * uiDpi;
        t.hPx = 112.0f * t.curScale * uiDpi;
        const float px = GetPickupXPercent();
        if (px >= 50.0f) {
            t.xPx = px * 0.01f * w - t.wPx;
            t.anchorMode = 3; // right-bottom
        } else {
            t.xPx = px * 0.01f * w;
            t.anchorMode = 4; // left-bottom
        }
        t.yPx = GetPickupYPercent() * 0.01f * h - t.hPx;
        dragTargets_.push_back(t);
    }

    // 11. Top-Center Map Text (ISAC Banner)
    {
        DragTarget t{};
        t.id = "isac";
        t.label = TrStr("drag.isac", "\xE5\x9C\xB0\xE5\x9B\xBE\xE6\x96\x87\xE6\x9C\xAC (ISAC)");
        t.cvarX = "sdiv_isac_x";
        t.cvarY = "sdiv_isac_y";
        t.cvarScale = "sdiv_isac_scale";
        t.curScale = GetIsacScale();
        t.wPx = 580.0f * t.curScale * uiDpi;
        t.hPx = 76.0f * t.curScale * uiDpi;
        t.xPx = GetIsacXPercent() * 0.01f * w - t.wPx * 0.5f;
        t.yPx = GetIsacYPercent() * 0.01f * h;
        t.anchorMode = 1; // center-top
        dragTargets_.push_back(t);
    }

    // 12. Mid-Left Squad Vote Card (VoteMenu)
    {
        DragTarget t{};
        t.id = "vote";
        t.label = TrStr("drag.vote", "\xE6\x8A\x95\xE7\xA5\xA8\xE5\xBC\xB9\xE7\xAA\x97 (Vote)");
        t.cvarX = "sdiv_vote_x";
        t.cvarY = "sdiv_vote_y";
        t.cvarScale = "sdiv_vote_scale";
        t.curScale = GetVoteScale();
        t.wPx = 328.0f * t.curScale * uiDpi;
        t.hPx = 122.0f * t.curScale * uiDpi;
        t.xPx = GetVoteXPercent() * 0.01f * w;
        t.yPx = GetVoteYPercent() * 0.01f * h;
        t.anchorMode = 0; // left-top
        dragTargets_.push_back(t);
    }

    // 13. Top-Center Native Weapon Selector Grid
    {
        DragTarget t{};
        t.id = "wpnsel";
        t.label = TrStr("drag.wpnsel", "\xE6\xAD\xA6\xE5\x99\xA8\xE9\x80\x89\xE6\x8B\xA9\xE6\xA0\x8F");
        t.cvarX = "sdiv_wpnsel_x";
        t.cvarY = "sdiv_wpnsel_y";
        t.cvarScale = "sdiv_wpnsel_scale";
        t.curScale = GetWpnSelScale();
        t.wPx = 520.0f * t.curScale * uiDpi;
        t.hPx = 104.0f * t.curScale * uiDpi;
        t.xPx = GetWpnSelXPercent() * 0.01f * w - t.wPx * 0.5f;
        t.yPx = GetWpnSelYPercent() * 0.01f * h;
        t.anchorMode = 1; // center-top
        dragTargets_.push_back(t);
    }

    // 14. Bottom-Left Division 2 Dual-State Chatbox (SayText + HUD_PRINTTALK)
    {
        DragTarget t{};
        t.id = "chat";
        t.label = TrStr("drag.chat", "\xE8\x81\x8A\xE5\xA4\xA9\xE6\xA1\x86 (Chat)");
        t.cvarX = "sdiv_chat_x";
        t.cvarY = "sdiv_chat_y";
        t.cvarScale = "sdiv_chat_scale";
        t.curScale = GetChatScale();
        t.wPx = GetChatWidthDp() * t.curScale * uiDpi;
        t.hPx = 224.0f * t.curScale * uiDpi;
        t.xPx = GetChatXPercent() * 0.01f * w;
        t.yPx = GetChatYPercent() * 0.01f * h - t.hPx;
        t.anchorMode = 4; // left-bottom
        dragTargets_.push_back(t);
    }

    // 15+. Dynamic Open Bridge v2 Server-Built Widgets (auto-added to drag mode!)
    if (showBridgeDrag_) {
        for (const auto& bw : bridge.GetWidgets()) {
            if (!bridge.IsWidgetEnabled(bw.id)) continue;
            DragTarget t{};
            t.id = "wgt_" + bw.id;
            t.widgetId = bw.id;
            t.label = bw.title;
            t.curScale = bridge.GetWidgetScale(bw.id) * GetEffectiveOverlayScale();
            const float wx = bridge.GetWidgetX(bw.id);
            const float wy = bridge.GetWidgetY(bw.id);
            float estH = (bw.style == "frameless" || bw.style == "frameless_c") ? 8.0f : 24.0f;
            for (const auto& blk : bw.blocks) {
                if (blk.type == WidgetBlockType::WpnIcon) estH += 64.0f;
                else if (blk.type == WidgetBlockType::Bar && blk.styleArg == "hero") estH += 34.0f;
                else if (blk.type == WidgetBlockType::Bar && blk.styleArg == "hairline") estH += 56.0f;
                else if (blk.type == WidgetBlockType::Text && blk.styleArg == "banner") estH += 82.0f;
                else if (blk.type == WidgetBlockType::Text && blk.styleArg == "summary") estH += 0.0f;
                else if (blk.type == WidgetBlockType::Hero) estH += 68.0f;
                else if (blk.type == WidgetBlockType::Feed) estH += 18.0f;
                else if (blk.type == WidgetBlockType::Meter) estH += 32.0f;
                else if (blk.type == WidgetBlockType::Pills) estH += 30.0f;
                else if (blk.type == WidgetBlockType::Divider) estH += 10.0f;
                else estH += 24.0f;
            }
            estH = (std::max)(estH, 52.0f);
            t.wPx = bw.widthDp * t.curScale * uiDpi;
            t.hPx = estH * t.curScale * uiDpi;
            if (bw.style == "banner" || bw.style == "frameless_c") {
                t.xPx = wx * 0.01f * w - t.wPx * 0.5f;
                t.anchorMode = 1; // center-top
            } else if (wx >= 50.0f) {
                t.xPx = wx * 0.01f * w - t.wPx;
                t.anchorMode = 2; // right-top
            } else {
                t.xPx = wx * 0.01f * w;
                t.anchorMode = 0; // left-top
            }
            t.yPx = wy * 0.01f * h;
            t.isBridge = true;
            dragTargets_.push_back(t);
        }
    }
}

void ConfigMenu::UpdateAndSync(int viewportWidth, int viewportHeight, int uiWidth, int uiHeight) {
    if (!doc_ || viewportWidth <= 0 || viewportHeight <= 0 || uiWidth <= 0 || uiHeight <= 0) return;

    const float dt = std::clamp(GetHudState().deltaTime, 0.001f, 0.05f);
    const bool wantDrawerVisible = isOpen_ && !drawerCollapsed_;
    if (wantDrawerVisible) {
        drawerAnim_ = (std::min)(1.0f, drawerAnim_ + dt * 6.5f);
    } else {
        if (drawerAnim_ > 0.0f) {
            drawerAnim_ = (std::max)(0.0f, drawerAnim_ - dt * 7.5f);
        }
    }

    const bool wantToolbarVisible = isOpen_ && drawerCollapsed_;
    if (wantToolbarVisible) {
        toolbarAnim_ = (std::min)(1.0f, toolbarAnim_ + dt * 7.0f);
    } else if (toolbarAnim_ > 0.0f) {
        toolbarAnim_ = (std::max)(0.0f, toolbarAnim_ - dt * 8.5f);
    }

    if (!isOpen_ && drawerAnim_ <= 0.005f && toolbarAnim_ <= 0.005f) {
        if (doc_->IsVisible()) doc_->Hide();
        return;
    }

    // Smooth tab content fade + gentle rise (uses padding-top, NEVER transform, to keep glScissor clipping!)
    // CRITICAL PERF: only write SetProperty while anim is moving — calling SetProperty("padding-top")
    // at 144Hz when settled invalidates the entire 250-node #menu-scroll layout every single frame!
    if (tabAnim_ < 1.0f) {
        tabAnim_ = (std::min)(1.0f, tabAnim_ + dt * 7.5f);
    }
    if (std::fabs(tabAnim_ - lastAppliedTabAnim_) > 0.0005f) {
        lastAppliedTabAnim_ = tabAnim_;
        if (Rml::Element* scrollEl = doc_->GetElementById("menu-scroll")) {
            const float tEase = EaseOutCubic(tabAnim_);
            char tOp[20], tPad[24];
            std::snprintf(tOp, sizeof(tOp), "%.2f", 0.15f + 0.85f * tEase);
            std::snprintf(tPad, sizeof(tPad), "%.1fdp", (1.0f - tEase) * 8.0f);
            scrollEl->SetProperty("opacity", tOp);
            scrollEl->SetProperty("padding-top", tPad);
        }
    }

    // Apply smooth cubic slide-in / slide-out using `left` (NOT `transform`!) so RmlUi keeps
    // hardware glScissor clipping enabled on #menu-scroll and scrolled items NEVER bleed over header!
    float ease = EaseOutCubic(drawerAnim_);
    if (std::fabs(drawerAnim_ - lastAppliedDrawerAnim_) > 0.0005f) {
        lastAppliedDrawerAnim_ = drawerAnim_;
        if (Rml::Element* drawerEl = doc_->GetElementById("menu-drawer")) {
            float offDp = -(1.0f - ease) * 416.0f;
            char leftBuf[32], opBuf[24];
            std::snprintf(leftBuf, sizeof(leftBuf), "%.1fdp", offDp);
            std::snprintf(opBuf, sizeof(opBuf), "%.2f", ease);
            drawerEl->SetProperty("left", leftBuf);
            drawerEl->SetProperty("opacity", opBuf);
        }
    }
    if (std::fabs(toolbarAnim_ - lastAppliedToolbarAnim_) > 0.0005f) {
        lastAppliedToolbarAnim_ = toolbarAnim_;
        if (Rml::Element* tbEl = doc_->GetElementById("drag-toolbar")) {
            const bool showTb = (toolbarAnim_ > 0.01f);
            tbEl->SetClass("hidden", !showTb);
            if (showTb) {
                const float tbEase = EaseOutCubic(toolbarAnim_);
                char topBuf[24], tbOp[20];
                std::snprintf(topBuf, sizeof(topBuf), "%.1fdp", -42.0f + tbEase * 56.0f);
                std::snprintf(tbOp, sizeof(tbOp), "%.2f", tbEase);
                tbEl->SetProperty("top", topBuf);
                tbEl->SetProperty("opacity", tbOp);
            }
        }
    }
    if (Rml::Element* lblEl = doc_->GetElementById("dtb-label")) {
        const char* wantTxt = dragMode_
                                  ? Tr("menu.dtb.drag", "\xE8\x87\xAA\xE7\x94\xB1\xE6\x8B\x96\xE6\x8B\xBD\xE5\xB8\x83\xE5\xB1\x80\xE4\xB8\xAD \xC2\xB7 \xE6\x8B\x96\xE6\xA1\x86\xE7\xA7\xBB\xE5\x8A\xA8 / \xE6\xBB\x9A\xE8\xBD\xAE\xE7\xBC\xA9\xE6\x94\xBE")
                                  : Tr("menu.dtb.collapsed", "\xE9\x9D\xA2\xE6\x9D\xBF\xE5\xB7\xB2\xE6\x94\xB6\xE8\xB5\xB7");
        if (lastDtbLabel_ != wantTxt) {
            lblEl->SetInnerRML(wantTxt);
            lastDtbLabel_ = wantTxt;
        }
    }
    if (Rml::Element* brEl = doc_->GetElementById("dtb-bridge-toggle")) {
        const bool hasBridgeWidgets = !ServerBridge::Instance().GetWidgets().empty();
        if (!hasBridgeWidgets) showBridgeDrag_ = false;
        brEl->SetClass("hidden", !dragMode_ || !hasBridgeWidgets);
        brEl->SetClass("active", showBridgeDrag_);
        const char* wantBr = showBridgeDrag_
                                 ? Tr("menu.dtb.bridge_hide", "\xE9\x9A\x90\xE8\x97\x8F\xE6\xA1\xA5\xE6\x8E\xA5\xE6\xA8\xA1\xE5\x9D\x97")
                                 : Tr("menu.dtb.bridge_show", "+ \xE6\xA1\xA5\xE6\x8E\xA5\xE6\xA8\xA1\xE5\x9D\x97");
        if (lastDtbBridge_ != wantBr) {
            brEl->SetInnerRML(wantBr);
            lastDtbBridge_ = wantBr;
        }
    }
    if (Rml::Element* expEl = doc_->GetElementById("dtb-expand")) {
        const char* wantExp = Tr("menu.dtb.expand", "\xE5\xB1\x95\xE5\xBC\x80\xE9\x9D\xA2\xE6\x9D\xBF");
        if (lastDtbExpand_ != wantExp) {
            expEl->SetInnerRML(wantExp);
            lastDtbExpand_ = wantExp;
        }
    }
    if (Rml::Element* exitDragEl = doc_->GetElementById("dtb-exit-drag")) {
        exitDragEl->SetClass("hidden", !dragMode_);
        const char* wantExit = Tr("menu.dtb.exit_drag", "\xE9\x80\x80\xE5\x87\xBA\xE6\x8B\x96\xE6\x8B\xBD");
        if (lastDtbExit_ != wantExit) {
            exitDragEl->SetInnerRML(wantExit);
            lastDtbExit_ = wantExit;
        }
    }
    if (Rml::Element* hintEl = doc_->GetElementById("drawer-hint")) {
        const char* wantHint = Tr("menu.hint", "HOME / ESC \xE5\xBC\x80\xE5\x85\xB3\xE9\x9D\xA2\xE6\x9D\xBF  \xC2\xB7  \xE6\x8B\x96\xE6\x8B\xBD\xE4\xB8\x8E\xE9\x9D\xA2\xE6\x9D\xBF\xE5\x8F\xAF\xE7\x8B\xAC\xE7\xAB\x8B\xE6\x94\xB6\xE5\xB1\x95");
        if (lastDrawerHint_ != wantHint) {
            hintEl->SetInnerRML(wantHint);
            lastDrawerHint_ = wantHint;
        }
    }
    const int wantCurVis = isOpen_ ? 1 : 0;
    if (wantCurVis != lastCursorVis_) {
        lastCursorVis_ = wantCurVis;
        if (Rml::Element* curEl = doc_->GetElementById("shd-cursor")) {
            curEl->SetProperty("opacity", isOpen_ ? "1.0" : "0.0");
        }
    }
    if (!isOpen_) {
        const int opKey = static_cast<int>(std::lround(ease * 100.0f));
        if (opKey != lastDragOvOp_) {
            lastDragOvOp_ = opKey;
            if (Rml::Element* dragEl = doc_->GetElementById("drag-overlay")) {
                char opBuf[24];
                std::snprintf(opBuf, sizeof(opBuf), "%.2f", ease);
                dragEl->SetProperty("opacity", opBuf);
            }
        }
        return;
    }

    // Keep SDL2 relative mouse mode disabled while customizer is open
    if (SdlGetRelativeMouseMode() != 0) {
        SdlSetRelativeMouseMode(0);
        SdlShowCursor(0);
    }

    lastUiW_ = uiWidth;
    lastUiH_ = uiHeight;
    lastUiDpi_ = context_ ? context_->GetDensityIndependentPixelRatio()
                          : (std::clamp(static_cast<float>(viewportHeight) / 1080.0f, 0.65f, 2.5f));

    // Read real Win32 mouse position mapped into logical HiDPI (uiWidth, uiHeight)
    HWND hwnd = WindowFromDC(wglGetCurrentDC());
    if (!hwnd) hwnd = GetActiveWindow();
    if (hwnd) {
        POINT pt{};
        if (GetCursorPos(&pt) && ScreenToClient(hwnd, &pt)) {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            int clientW = (std::max)(1, static_cast<int>(rc.right - rc.left));
            int clientH = (std::max)(1, static_cast<int>(rc.bottom - rc.top));
            mouseX_ = std::clamp(static_cast<int>(static_cast<float>(pt.x) * uiWidth / clientW), 0, uiWidth - 1);
            mouseY_ = std::clamp(static_cast<int>(static_cast<float>(pt.y) * uiHeight / clientH), 0, uiHeight - 1);
        }
    }

    const bool mouseMoved = (mouseX_ != lastCursorX_ || mouseY_ != lastCursorY_);
    if (mouseMoved) {
        lastCursorX_ = mouseX_;
        lastCursorY_ = mouseY_;
        if (context_) {
            context_->ProcessMouseMove(mouseX_, mouseY_, 0);
        }
        if (Rml::Element* curEl = doc_->GetElementById("shd-cursor")) {
            char xb[24], yb[24];
            std::snprintf(xb, sizeof(xb), "%dpx", mouseX_);
            std::snprintf(yb, sizeof(yb), "%dpx", mouseY_);
            curEl->SetProperty("left", xb);
            curEl->SetProperty("top", yb);
        }
    }

    // Continuous 60fps smooth slider dragging while left mouse button is held
    if (sliderDrag_.active) {
        if (mouseBtnDown_[0]) {
            if (mouseMoved) {
                ApplySliderDragAtX(static_cast<float>(mouseX_));
            }
        } else {
            sliderDrag_.active = false;
            lastScrollRml_.clear();
            menuDirty_ = true;
        }
    }

    if (lastDragOvOp_ != 100) {
        lastDragOvOp_ = 100;
        if (Rml::Element* dragEl = doc_->GetElementById("drag-overlay")) {
            dragEl->SetProperty("opacity", "1.0");
        }
    }

    bool draggedNow = false;
    if (dragMode_) {
        BuildDragTargets(uiWidth, uiHeight, lastUiDpi_);

        // Active drag update with magnetic snap alignment guidelines (screen center + sibling box edges)
        if (!draggingId_.empty() && mouseMoved) {
            snapGuideX_ = -1.0f;
            snapGuideY_ = -1.0f;
            for (const auto& t : dragTargets_) {
                if (t.id == draggingId_) {
                    float newLeft = static_cast<float>(mouseX_) - dragGrabOffX_;
                    float newTop = static_cast<float>(mouseY_) - dragGrabOffY_;

                    // Magnetic snap candidates (within 7dp threshold)
                    const float snapThresh = 7.0f * lastUiDpi_;
                    float bestDx = snapThresh + 1.0f;
                    float bestSnapLeft = newLeft;
                    float bestGuideX = -1.0f;
                    auto trySnapX = [&](float targetLineX) {
                        const float dL = std::fabs(newLeft - targetLineX);
                        if (dL < bestDx) { bestDx = dL; bestSnapLeft = targetLineX; bestGuideX = targetLineX; }
                        const float dC = std::fabs((newLeft + t.wPx * 0.5f) - targetLineX);
                        if (dC < bestDx) { bestDx = dC; bestSnapLeft = targetLineX - t.wPx * 0.5f; bestGuideX = targetLineX; }
                        const float dR = std::fabs((newLeft + t.wPx) - targetLineX);
                        if (dR < bestDx) { bestDx = dR; bestSnapLeft = targetLineX - t.wPx; bestGuideX = targetLineX; }
                    };

                    float bestDy = snapThresh + 1.0f;
                    float bestSnapTop = newTop;
                    float bestGuideY = -1.0f;
                    auto trySnapY = [&](float targetLineY) {
                        const float dT = std::fabs(newTop - targetLineY);
                        if (dT < bestDy) { bestDy = dT; bestSnapTop = targetLineY; bestGuideY = targetLineY; }
                        const float dM = std::fabs((newTop + t.hPx * 0.5f) - targetLineY);
                        if (dM < bestDy) { bestDy = dM; bestSnapTop = targetLineY - t.hPx * 0.5f; bestGuideY = targetLineY; }
                        const float dB = std::fabs((newTop + t.hPx) - targetLineY);
                        if (dB < bestDy) { bestDy = dB; bestSnapTop = targetLineY - t.hPx; bestGuideY = targetLineY; }
                    };

                    // Screen centerlines
                    trySnapX(static_cast<float>(uiWidth) * 0.5f);
                    trySnapY(static_cast<float>(uiHeight) * 0.5f);

                    // Sibling box edges & centers
                    for (const auto& other : dragTargets_) {
                        if (other.id == t.id) continue;
                        trySnapX(other.xPx);
                        trySnapX(other.xPx + other.wPx * 0.5f);
                        trySnapX(other.xPx + other.wPx);
                        trySnapY(other.yPx);
                        trySnapY(other.yPx + other.hPx * 0.5f);
                        trySnapY(other.yPx + other.hPx);
                    }

                    if (bestDx <= snapThresh) {
                        newLeft = bestSnapLeft;
                        snapGuideX_ = bestGuideX;
                    }
                    if (bestDy <= snapThresh) {
                        newTop = bestSnapTop;
                        snapGuideY_ = bestGuideY;
                    }

                    float anchorX = newLeft;
                    float anchorY = newTop;
                    if (t.anchorMode == 1) anchorX = newLeft + t.wPx * 0.5f;
                    else if (t.anchorMode == 2) anchorX = newLeft + t.wPx;
                    else if (t.anchorMode == 3) { anchorX = newLeft + t.wPx; anchorY = newTop + t.hPx; }
                    else if (t.anchorMode == 4) { anchorX = newLeft; anchorY = newTop + t.hPx; }

                    float pctX = std::clamp(anchorX * 100.0f / static_cast<float>(uiWidth), 0.8f, 99.0f);
                    float pctY = std::clamp(anchorY * 100.0f / static_cast<float>(uiHeight), 0.8f, 98.0f);
                    if (!t.widgetId.empty()) {
                        ServerBridge::Instance().SetWidgetPos(t.widgetId, pctX, pctY);
                    } else {
                        // Decouple auto-docked info/notify rail on first minimap drag so moving minimap doesn't pull it along!
                        if (t.id == "minimap" && IsRailAutoX()) {
                            const float autoOffPct = 164.0f * GetMinimapScale() * lastUiDpi_ * 100.0f / static_cast<float>(uiWidth);
                            SetCvarFloat("sdiv_rail_x", std::clamp(GetMinimapXPercent() + autoOffPct, 0.5f, 80.0f));
                            SetCvarFloat("sdiv_rail_y", GetMinimapYPercent());
                        }
                        SetCvarFloat(t.cvarX, pctX);
                        SetCvarFloat(t.cvarY, pctY);
                    }
                    BuildDragTargets(uiWidth, uiHeight, lastUiDpi_);
                    draggedNow = true;
                    break;
                }
            }
        } else if (draggingId_.empty()) {
            snapGuideX_ = -1.0f;
            snapGuideY_ = -1.0f;
        }
    }

    // Throttle idle SyncMenuDom string generation to 10Hz; still 0ms immediate on any click/drag/tab/wheel!
    const double now = GetHudState().elapsedTime;
    const bool dueSync = menuDirty_ || draggedNow || (now - lastMenuSyncAt_ >= 0.10) || (now < lastMenuSyncAt_);
    if (dueSync) {
        menuDirty_ = false;
        lastMenuSyncAt_ = now;
        SyncMenuDom(uiWidth, uiHeight, lastUiDpi_);
    }
}

void ConfigMenu::PostContextUpdate() {
    if (!hasPendingScrollRestore_ || !doc_) return;
    hasPendingScrollRestore_ = false;
    if (Rml::Element* scrollEl = doc_->GetElementById("menu-scroll")) {
        scrollEl->SetScrollTop(pendingScrollTop_);
    }
}

void ConfigMenu::SyncMenuDom(int /*viewportWidth*/, int /*viewportHeight*/, float /*dpi*/) {
    if (!doc_) return;

    // 1. Update Free-Drag Layout Boxes (showing live per-module scale badge)
    if (Rml::Element* dragEl = doc_->GetElementById("drag-overlay")) {
        std::string rml;
        if (dragMode_) {
            for (const auto& t : dragTargets_) {
                bool active = (t.id == draggingId_);
                char boxSty[128], scBuf[24];
                std::snprintf(boxSty, sizeof(boxSty), "left: %.1fpx; top: %.1fpx; width: %.1fpx; height: %.1fpx;",
                              t.xPx, t.yPx, t.wPx, t.hPx);
                std::snprintf(scBuf, sizeof(scBuf), "  %.2fx", t.curScale);
                std::string boxCls = "drag-box";
                if (t.isBridge) boxCls += " bridge";
                if (active) boxCls += " active";
                rml += "<div class=\"" + boxCls + "\" style=\"";
                rml += boxSty;
                rml += "\"><span class=\"drag-tag\">";
                rml += t.label;
                rml += scBuf;
                rml += "</span></div>";
            }
            if (!draggingId_.empty()) {
                if (snapGuideX_ >= 0.0f) {
                    char gxBuf[48];
                    std::snprintf(gxBuf, sizeof(gxBuf), "<div class=\"drag-guide-v\" style=\"left: %.0fpx;\"></div>", snapGuideX_);
                    rml += gxBuf;
                }
                if (snapGuideY_ >= 0.0f) {
                    char gyBuf[48];
                    std::snprintf(gyBuf, sizeof(gyBuf), "<div class=\"drag-guide-h\" style=\"top: %.0fpx;\"></div>", snapGuideY_);
                    rml += gyBuf;
                }
            }
        }
        if (rml != lastDragRml_) {
            dragEl->SetInnerRML(rml);
            lastDragRml_ = std::move(rml);
        }
    }

    // 2. Update Fixed Top Action Bar (Master Toggle + Free-Drag + Collapse + ESC) & 4 Tabs
    if (Rml::Element* topEl = doc_->GetElementById("menu-drawer-top")) {
        const bool enabled = IsPluginEnabled();
        std::string topRml;
        topRml += "<div class=\"menu-top-actions\">";
        topRml += enabled
                      ? ("<div class=\"menu-master-btn on\" data-act=\"tog:sdiv_enable\">" + TrStr("menu.master.on", "\xE6\x80\xBB\xE5\xBC\x80\xE5\x85\xB3: \xE5\xBC\x80") + "</div>")
                      : ("<div class=\"menu-master-btn\" data-act=\"tog:sdiv_enable\">" + TrStr("menu.master.off", "\xE6\x80\xBB\xE5\xBC\x80\xE5\x85\xB3: \xE5\x85\xB3") + "</div>");
        topRml += dragMode_
                      ? ("<div class=\"menu-big-btn active\" data-act=\"drag_toggle\">" + TrStr("menu.drag.on", "\xE8\x87\xAA\xE7\x94\xB1\xE6\x8B\x96\xE6\x8B\xBD: \xE5\xBC\x80") + "</div>")
                      : ("<div class=\"menu-big-btn\" data-act=\"drag_toggle\">" + TrStr("menu.drag.off", "\xE8\x87\xAA\xE7\x94\xB1\xE6\x8B\x96\xE6\x8B\xBD: \xE5\x85\xB3") + "</div>");
        topRml += "<div class=\"menu-sub-btn\" data-act=\"drawer_collapse\">" + TrStr("menu.collapse", "\xE6\x94\xB6\xE8\xB5\xB7") + "</div>";
        topRml += "<div class=\"menu-close-btn\" data-act=\"close\">ESC</div></div>";

        topRml += "<div class=\"menu-tabs\">";
        topRml += (activeTab_ == 0)
                      ? ("<div class=\"menu-tab active\" data-act=\"tab:combat\">" + TrStr("tab.combat", "\xE6\x88\x98\xE6\x96\x97 HUD") + "</div>")
                      : ("<div class=\"menu-tab\" data-act=\"tab:combat\">" + TrStr("tab.combat", "\xE6\x88\x98\xE6\x96\x97 HUD") + "</div>");
        topRml += (activeTab_ == 1)
                      ? ("<div class=\"menu-tab active\" data-act=\"tab:system\">" + TrStr("tab.system", "\xE6\x88\x98\xE5\x9C\xBA\xE7\xB3\xBB\xE7\xBB\x9F") + "</div>")
                      : ("<div class=\"menu-tab\" data-act=\"tab:system\">" + TrStr("tab.system", "\xE6\x88\x98\xE5\x9C\xBA\xE7\xB3\xBB\xE7\xBB\x9F") + "</div>");
        topRml += (activeTab_ == 2)
                      ? ("<div class=\"menu-tab active\" data-act=\"tab:debug\">" + TrStr("tab.debug", "\xE9\x85\x8D\xE7\xBD\xAE\xE9\xA2\x84\xE8\xA7\x88") + "</div>")
                      : ("<div class=\"menu-tab\" data-act=\"tab:debug\">" + TrStr("tab.debug", "\xE9\x85\x8D\xE7\xBD\xAE\xE9\xA2\x84\xE8\xA7\x88") + "</div>");
        topRml += (activeTab_ == 3)
                      ? ("<div class=\"menu-tab active\" data-act=\"tab:bridge\">" + TrStr("tab.bridge", "\xE6\x9C\x8D\xE5\x8A\xA1\xE7\xAB\xAF\xE6\xA1\xA5\xE6\x8E\xA5") + "</div>")
                      : ("<div class=\"menu-tab\" data-act=\"tab:bridge\">" + TrStr("tab.bridge", "\xE6\x9C\x8D\xE5\x8A\xA1\xE7\xAB\xAF\xE6\xA1\xA5\xE6\x8E\xA5") + "</div>");
        topRml += "</div>";
        if (topRml != lastTopRml_) {
            topEl->SetInnerRML(topRml);
            lastTopRml_ = std::move(topRml);
        }
    }

    // While actively dragging a slider, its fill & label are updated directly in-place at 60fps ->
    // skip rebuilding #menu-scroll completely so dragging is buttery smooth with zero scroll jump!
    if (sliderDrag_.active) {
        return;
    }

    // 3. Update Strictly Clipped Scrollable Controls (#menu-scroll) while preserving scrollTop!
    if (Rml::Element* scrollEl = doc_->GetElementById("menu-scroll")) {
        // Shared White-first 7-color palette labels
        const char* kColorLabels[7] = {
            Tr("color.0", "\xE7\x99\xBD"), Tr("color.1", "\xE6\xA9\x99"),
            Tr("color.2", "\xE7\xBB\xBF"), Tr("color.3", "\xE9\x9D\x92"),
            Tr("color.4", "\xE7\xBA\xA2"), Tr("color.5", "\xE9\xBB\x84"),
            Tr("color.6", "\xE7\xB4\xAB")
        };

        std::string rml;

        if (activeTab_ == 0) {
            // Card 1: 主战斗面板 (including instant 0ms Language selector at top!)
            rml += "<div class=\"cfg-group\"><div class=\"cfg-group-hdr\">" + TrStr("grp.main_hud", "\xE4\xB8\xBB\xE6\x88\x98\xE6\x96\x97\xE9\x9D\xA2\xE6\x9D\xBF") + "</div>";
            {
                int langMode = GetLangMode();
                const char* langLabels[3] = {
                    Tr("lang.auto", "\xE8\x87\xAA\xE5\x8A\xA8 / Auto"),
                    Tr("lang.zh", "\xE7\xAE\x80\xE4\xBD\x93\xE4\xB8\xAD\xE6\x96\x87"),
                    Tr("lang.en", "English")
                };
                rml += "<div class=\"cfg-section-title\">" + TrStr("lbl.lang", "\xE7\x95\x8C\xE9\x9D\xA2\xE8\xAF\xAD\xE8\xA8\x80 (Language)") + "</div><div class=\"cfg-btn-row\">";
                for (int i = 0; i < 3; ++i) {
                    rml += (langMode == i) ? "<div class=\"cfg-chip-btn active\" data-act=\"set:sdiv_lang:" : "<div class=\"cfg-chip-btn\" data-act=\"set:sdiv_lang:";
                    rml += std::to_string(i) + "\">" + std::string(langLabels[i]) + "</div>";
                }
                rml += "</div>";
            }
            rml += MakeToggleRow("sdiv_vitals", Tr("lbl.vitals", "\xE8\xA1\x80\xE7\x94\xB2\xE4\xB8\x8E\xE5\xBC\xB9\xE8\x8D\xAF\xE9\x9D\xA2\xE6\x9D\xBF"), IsVitalsEnabled());
            rml += MakeToggleRow("sdiv_hev_status", Tr("lbl.hev_status", "HEV \xE5\xBC\x82\xE5\xB8\xB8\xE7\x8A\xB6\xE6\x80\x81\xE8\xAD\xA6\xE5\x91\x8A\xE5\x9B\xBE\xE6\xA0\x87"), IsHevStatusEnabled());
            rml += MakeToggleRow("sdiv_hide_vanilla", Tr("lbl.hide_vanilla", "\xE9\x9A\x90\xE8\x97\x8F\xE5\x8E\x9F\xE7\x89\x88\xE8\xA1\x80\xE7\x94\xB2\xE4\xB8\x8E\xE5\xBC\xB9\xE8\x8D\xAF"), IsHideVanillaEnabled());
            rml += MakeToggleRow("sdiv_hide_spec", Tr("lbl.hide_spec", "\xE8\xA7\x82\xE6\x88\x98\xE4\xB8\x8E\xE6\xAD\xBB\xE4\xBA\xA1\xE6\x97\xB6\xE8\x87\xAA\xE5\x8A\xA8\xE9\x9A\x90\xE8\x97\x8F"), IsHideSpecEnabled());
            rml += MakeToggleRow("sdiv_blur", Tr("lbl.blur", "\xE8\x83\x8C\xE6\x99\xAF\xE6\xAF\x9B\xE7\x8E\xBB\xE7\x92\x83\xE6\xA8\xA1\xE7\xB3\x8A"), IsBlurEnabled());
            rml += MakeSliderRow("sdiv_glass_alpha", Tr("lbl.glass_alpha", "\xE6\xAF\x9B\xE7\x8E\xBB\xE7\x92\x83\xE4\xB8\x8D\xE9\x80\x8F\xE6\x98\x8E\xE5\xBA\xA6"), GetGlassAlpha(), 0.20f, 0.90f, 0.05f, "%.2f");
            rml += MakeToggleRow("sdiv_vignette", Tr("lbl.vignette", "\xE4\xBD\x8E\xE8\xA1\x80/\xE7\xA2\x8E\xE7\x94\xB2\xE5\xB1\x8F\xE5\xB9\x95\xE8\xBE\xB9\xE7\xBC\x98\xE6\x9A\x97\xE8\xA7\x92"), IsVignetteEnabled());
            rml += MakeSliderRow("sdiv_vignette_alpha", Tr("lbl.vignette_alpha", "\xE8\xBE\xB9\xE7\xBC\x98\xE6\x9A\x97\xE8\xA7\x92\xE6\xB5\x93\xE5\xBA\xA6"), GetVignetteAlpha(), 0.15f, 1.00f, 0.05f, "%.2f");
            rml += MakeSliderRow("sdiv_tilt_strength", Tr("lbl.tilt", "3D \xE5\x80\xBE\xE8\xA7\x92\xE5\xBC\xBA\xE5\xBA\xA6"), GetTiltStrength(), 0.0f, 1.8f, 0.1f, "%.1f");
            rml += MakeSliderRow("sdiv_sway_strength", Tr("lbl.sway", "3D \xE6\x83\xAF\xE6\x80\xA7\xE5\xB9\x85\xE5\xBA\xA6"), GetSwayStrength(), 0.0f, 1.8f, 0.1f, "%.1f");
            rml += MakeSliderRow("sdiv_glitch_strength", Tr("lbl.glitch", "\xE5\x8F\x97\xE5\x87\xBB\xE5\xBE\xAE\xE9\xA2\xA4\xE4\xB8\x8E\xE7\xA2\x8E\xE7\x94\xB2\xE5\xBC\xBA\xE5\xBA\xA6"), GetGlitchStrength(), 0.0f, 1.8f, 0.1f, "%.1f");
            rml += MakeSliderRow("sdiv_hud_scale", Tr("lbl.hud_scale", "\xE4\xB8\xBB\xE9\x9D\xA2\xE6\x9D\xBF\xE7\xBC\xA9\xE6\x94\xBE"), GetHudScale(), 0.65f, 1.50f, 0.05f, "%.2fx");
            {
                auto slotParts = SplitStr(GetSlotsConfig(), ',');
                while (slotParts.size() < 4) slotParts.push_back("none");
                rml += "<div class=\"cfg-section-title\">" + TrStr("lbl.tactical_slots", "\xE5\x8F\xB3\xE4\xBE\xA7 2x2 \xE6\x88\x98\xE6\x9C\xAF\xE6\xA0\xBC (\xE7\x82\xB9\xE5\x87\xBB\xE5\x88\x87\xE6\x8D\xA2)") + "</div><div class=\"cfg-slot-grid\">";
                for (int i = 0; i < 4; ++i) {
                    rml += "<div class=\"cfg-slot-btn\" data-act=\"slot:" + std::to_string(i) + "\">";
                    rml += "<span class=\"slot-idx\">#" + std::to_string(i + 1) + "</span>";
                    rml += "<span class=\"slot-val\">" + SlotDisplayLabel(slotParts[static_cast<size_t>(i)]) + "</span></div>";
                }
                rml += "</div>";
            }
            rml += "</div>";

            // Card 2: 自定义准心
            rml += "<div class=\"cfg-group\"><div class=\"cfg-group-hdr\">" + TrStr("grp.crosshair", "\xE8\x87\xAA\xE5\xAE\x9A\xE4\xB9\x89\xE5\x87\x86\xE5\xBF\x83") + "</div>";
            rml += MakeToggleRow("sdiv_crosshair", Tr("lbl.xhair_en", "\xE5\x90\xAF\xE7\x94\xA8\xE8\x87\xAA\xE5\xAE\x9A\xE4\xB9\x89\xE5\x87\x86\xE5\xBF\x83"), IsDivisionCrosshairEnabled());
            {
                int xStyle = GetCrosshairStyle();
                rml += "<div class=\"cfg-section-title\">" + TrStr("lbl.xhair_style", "\xE5\x87\x86\xE5\xBF\x83\xE5\xBD\xA2\xE6\x80\x81") + "</div><div class=\"cfg-btn-row\">";
                const char* xsLabels[5] = {
                    Tr("xhair.s0", "\xE5\x8D\x81\xE5\xAD\x97"), Tr("xhair.s1", "\xE5\x9C\x86\xE7\x82\xB9"),
                    Tr("xhair.s2", "\xE6\x8B\xAC\xE5\x8F\xB7"), Tr("xhair.s3", "\xE5\x9C\x86\xE7\x8E\xAF"),
                    Tr("xhair.s4", "T\xE5\x9E\x8B")
                };
                for (int i = 0; i < 5; ++i) {
                    rml += (xStyle == i) ? "<div class=\"cfg-chip-btn active\" data-act=\"set:sdiv_xhair_style:" : "<div class=\"cfg-chip-btn\" data-act=\"set:sdiv_xhair_style:";
                    rml += std::to_string(i) + "\">" + std::string(xsLabels[i]) + "</div>";
                }
                rml += "</div>";

                int xColor = GetCrosshairColor();
                rml += "<div class=\"cfg-section-title\">" + TrStr("lbl.xhair_color", "\xE5\x87\x86\xE5\xBF\x83\xE9\x85\x8D\xE8\x89\xB2") + "</div><div class=\"cfg-btn-row\">";
                for (int i = 0; i < 7; ++i) {
                    rml += (xColor == i) ? "<div class=\"cfg-chip-btn active\" data-act=\"set:sdiv_xhair_color:" : "<div class=\"cfg-chip-btn\" data-act=\"set:sdiv_xhair_color:";
                    rml += std::to_string(i) + "\">" + std::string(kColorLabels[i]) + "</div>";
                }
                rml += "</div>";
            }
            rml += MakeSliderRow("sdiv_xhair_size", Tr("lbl.xhair_size", "\xE5\x87\x86\xE5\xBF\x83\xE8\x87\x82\xE9\x95\xBF"), GetCrosshairSize(), 2.0f, 24.0f, 1.0f, "%.0f px");
            rml += MakeSliderRow("sdiv_xhair_thick", Tr("lbl.xhair_thick", "\xE7\xBA\xBF\xE6\x9D\xA1\xE7\xB2\x97\xE7\xBB\x86"), GetCrosshairThick(), 1.0f, 5.0f, 0.2f, "%.1f px");
            rml += MakeSliderRow("sdiv_xhair_gap", Tr("lbl.xhair_gap", "\xE4\xB8\xAD\xE5\xBF\x83\xE9\x97\xB4\xE8\xB7\x9D"), GetCrosshairGap(), 0.0f, 16.0f, 1.0f, "%.0f px");
            rml += MakeSliderRow("sdiv_xhair_alpha", Tr("lbl.xhair_alpha", "\xE9\x80\x8F\xE6\x98\x8E\xE5\xBA\xA6"), GetCrosshairAlpha(), 0.20f, 1.00f, 0.05f, "%.2f");
            rml += MakeToggleRow("sdiv_xhair_dot", Tr("lbl.xhair_dot", "\xE4\xB8\xAD\xE5\xBF\x83\xE5\x9C\x86\xE7\x82\xB9"), IsCrosshairDotEnabled());
            rml += MakeToggleRow("sdiv_xhair_outline", Tr("lbl.xhair_outline", "\xE9\xBB\x91\xE8\x89\xB2\xE6\x8F\x8F\xE8\xBE\xB9"), IsCrosshairOutlineEnabled());
            rml += MakeToggleRow("sdiv_xhair_dynamic", Tr("lbl.xhair_dynamic", "\xE7\xA7\xBB\xE5\x8A\xA8\xE4\xB8\x8E\xE5\xBC\x80\xE7\x81\xAB\xE6\x89\xA9\xE6\x95\xA3"), IsCrosshairDynamicEnabled());
            rml += "</div>";

            // Card 3: 准心弹夹弧与换弹环 (#7)
            rml += "<div class=\"cfg-group\"><div class=\"cfg-group-hdr\">" + TrStr("grp.arc", "\xE5\x87\x86\xE5\xBF\x83\xE5\xBC\xB9\xE5\xA4\xB9\xE5\xBC\xA7\xE4\xB8\x8E\xE6\x8D\xA2\xE5\xBC\xB9\xE7\x8E\xAF") + "</div>";
            rml += MakeToggleRow("sdiv_crosshair_ammo", Tr("lbl.arc_en", "\xE5\x90\xAF\xE7\x94\xA8\xE5\xBC\xB9\xE5\xA4\xB9\xE5\xBC\xA7\xE4\xB8\x8E\xE6\x8D\xA2\xE5\xBC\xB9\xE7\x8E\xAF"), IsCrosshairAmmoEnabled());
            {
                int aPos = GetArcPos();
                const char* posLabels[8] = {
                    Tr("arc.p0", "\xE5\x8F\xB3\xE4\xB8\x8B"), Tr("arc.p1", "\xE5\xB7\xA6\xE4\xB8\x8B"),
                    Tr("arc.p2", "\xE5\x8F\xB3\xE4\xB8\x8A"), Tr("arc.p3", "\xE5\xB7\xA6\xE4\xB8\x8A"),
                    Tr("arc.p4", "\xE5\x8F\xB3\xE4\xBE\xA7"), Tr("arc.p5", "\xE5\xB7\xA6\xE4\xBE\xA7"),
                    Tr("arc.p6", "\xE4\xB8\x8A\xE4\xBE\xA7"), Tr("arc.p7", "\xE4\xB8\x8B\xE4\xBE\xA7")
                };
                rml += "<div class=\"cfg-section-title\">" + TrStr("lbl.arc_pos", "\xE5\xBC\xB9\xE5\xA4\xB9\xE5\xBC\xA7\xE6\x96\xB9\xE4\xBD\x8D") + "</div>";
                rml += "<div class=\"cfg-btn-row tight\">";
                for (int i = 0; i < 4; ++i) {
                    rml += (aPos == i) ? "<div class=\"cfg-chip-btn active\" data-act=\"set:sdiv_arc_pos:" : "<div class=\"cfg-chip-btn\" data-act=\"set:sdiv_arc_pos:";
                    rml += std::to_string(i) + "\">" + std::string(posLabels[i]) + "</div>";
                }
                rml += "</div><div class=\"cfg-btn-row\">";
                for (int i = 4; i < 8; ++i) {
                    rml += (aPos == i) ? "<div class=\"cfg-chip-btn active\" data-act=\"set:sdiv_arc_pos:" : "<div class=\"cfg-chip-btn\" data-act=\"set:sdiv_arc_pos:";
                    rml += std::to_string(i) + "\">" + std::string(posLabels[i]) + "</div>";
                }
                rml += "</div>";

                int aColor = GetArcColor();
                rml += "<div class=\"cfg-section-title\">" + TrStr("lbl.arc_color", "\xE5\xBC\xA7\xE7\xBA\xBF\xE9\x85\x8D\xE8\x89\xB2") + "</div><div class=\"cfg-btn-row\">";
                for (int i = 0; i < 7; ++i) {
                    rml += (aColor == i) ? "<div class=\"cfg-chip-btn active\" data-act=\"set:sdiv_arc_color:" : "<div class=\"cfg-chip-btn\" data-act=\"set:sdiv_arc_color:";
                    rml += std::to_string(i) + "\">" + std::string(kColorLabels[i]) + "</div>";
                }
                rml += "</div>";
            }
            rml += MakeSliderRow("sdiv_arc_radius", Tr("lbl.arc_radius", "\xE7\x8E\xAF\xE7\xBB\x95\xE5\x8D\x8A\xE5\xBE\x84"), GetArcRadius(), 16.0f, 48.0f, 1.0f, "%.0f dp");
            rml += MakeSliderRow("sdiv_arc_thick", Tr("lbl.arc_thick", "\xE7\xBA\xBF\xE6\x9D\xA1\xE7\xB2\x97\xE7\xBB\x86"), GetArcThick(), 1.0f, 4.0f, 0.2f, "%.1f dp");
            rml += MakeSliderRow("sdiv_arc_alpha", Tr("lbl.arc_alpha", "\xE9\x80\x8F\xE6\x98\x8E\xE5\xBA\xA6"), GetArcAlpha(), 0.20f, 1.00f, 0.05f, "%.2f");
            rml += "</div>";

            // Card 4: 命中与受击反馈 (Cleanly separated from Weapon Selector!)
            rml += "<div class=\"cfg-group\"><div class=\"cfg-group-hdr\">" + TrStr("grp.hit_fb", "\xE5\x91\xBD\xE4\xB8\xAD\xE4\xB8\x8E\xE5\x8F\x97\xE5\x87\xBB\xE5\x8F\x8D\xE9\xA6\x88") + "</div>";
            rml += MakeToggleRow("sdiv_hitmarker", Tr("lbl.hitmarker", "\xE5\x87\x86\xE6\x98\x9F\xE5\x91\xBD\xE4\xB8\xAD\xE6\xA0\x87\xE8\xAE\xB0 (X)"), IsHitmarkerEnabled());
            {
                int hmStyle = GetHitmarkerStyle();
                rml += "<div class=\"cfg-section-title\">" + TrStr("lbl.hm_style", "\xE5\x87\x86\xE6\x98\x9F\xE6\xA0\x87\xE8\xAE\xB0\xE6\xA0\xB7\xE5\xBC\x8F") + "</div><div class=\"cfg-btn-row\">";
                const char* hmLabels[3] = {
                    Tr("hm.s0", "\xE5\x85\xA8\xE5\xA2\x83 X"),
                    Tr("hm.s1", "\xE5\x8F\x8C\xE6\x9D\xA0\xE5\x8A\xA0\xE5\xBC\xBA"),
                    Tr("hm.s2", "\xE6\x9E\x81\xE7\xAE\x80\xE7\xBB\x86\xE5\x8F\x89")
                };
                for (int i = 0; i < 3; ++i) {
                    rml += (hmStyle == i) ? "<div class=\"cfg-chip-btn active\" data-act=\"set:sdiv_hitmarker_style:" : "<div class=\"cfg-chip-btn\" data-act=\"set:sdiv_hitmarker_style:";
                    rml += std::to_string(i) + "\">" + std::string(hmLabels[i]) + "</div>";
                }
                rml += "</div>";
            }
            rml += MakeToggleRow("sdiv_damage_arc", Tr("lbl.dmg_arc", "\xE5\x8F\x97\xE5\x87\xBB\xE6\x96\xB9\xE5\x90\x91\xE6\x8C\x87\xE7\xA4\xBA"), IsDamageArcEnabled());
            rml += MakeToggleRow("sdiv_grenade_warn", Tr("lbl.grenade_warn", "\xE5\x8E\x9F\xE7\x94\x9F\xE6\x89\x8B\xE9\x9B\xB7\xE9\xA2\x84\xE8\xAD\xA6 (\xE6\x96\xB9\xE5\x90\x91+\xE8\xB7\x9D\xE7\xA6\xBB)"), IsGrenadeWarnEnabled());
            rml += MakeSliderRow("sdiv_grenade_range", Tr("lbl.grenade_range", "\xE6\x89\x8B\xE9\x9B\xB7\xE9\xA2\x84\xE8\xAD\xA6\xE5\x8D\x8A\xE5\xBE\x84"), GetGrenadeWarnRangeMeters(), 4.0f, 25.0f, 1.0f, "%.0f m");
            rml += "</div>";

            // Card 5: 武器选择栏与装备卡 (Separate card with customizable column count & native weapon card!)
            rml += "<div class=\"cfg-group\"><div class=\"cfg-group-hdr\">" + TrStr("grp.wpnsel", "\xE6\xAD\xA6\xE5\x99\xA8\xE9\x80\x89\xE6\x8B\xA9\xE6\xA0\x8F\xE4\xB8\x8E\xE8\xA3\x85\xE5\xA4\x87\xE5\x8D\xA1") + "</div>";
            rml += MakeToggleRow("sdiv_wpn_selector", Tr("lbl.wpnsel_en", "\xE5\x90\xAF\xE7\x94\xA8\xE5\x85\xA8\xE5\xA2\x83\xE6\xAD\xA6\xE5\x99\xA8\xE9\x80\x89\xE6\x8B\xA9\xE6\xA0\x8F"), IsWeaponSelectorEnabled());
            rml += MakeSliderRow("sdiv_wpn_cols", Tr("lbl.wpn_cols", "\xE6\xAF\x8F\xE8\xA1\x8C\xE5\x88\x97\xE6\x95\xB0"), static_cast<float>(GetWeaponSelectorCols()), 2.0f, 6.0f, 1.0f, Tr("fmt.cols", "%.0f \xE5\x88\x97"));
            rml += MakeSliderRow("sdiv_wpnsel_scale", Tr("lbl.wpnsel_scale", "\xE6\xAD\xA6\xE5\x99\xA8\xE9\x80\x89\xE6\x8B\xA9\xE6\xA0\x8F\xE7\xBC\xA9\xE6\x94\xBE"), g_engfuncs.pfnGetCvarFloat ? g_engfuncs.pfnGetCvarFloat("sdiv_wpnsel_scale") : 1.0f, 0.65f, 1.40f, 0.05f, "%.2fx");
            rml += MakeToggleRow("sdiv_wpn_card", Tr("lbl.wpn_card", "\xE5\x8E\x9F\xE7\x94\x9F\xE6\xAD\xA6\xE5\x99\xA8\xE8\xA3\x85\xE5\xA4\x87\xE5\x8D\xA1 (\xE5\x88\x87\xE6\x9E\xAA\xE6\x98\xBE\xE7\xA4\xBA\xE5\x89\xAA\xE5\xBD\xB1)"), IsWeaponCardEnabled());
            rml += MakeSliderRow("sdiv_wpn_scale", Tr("lbl.wpn_scale", "\xE5\x8E\x9F\xE7\x94\x9F\xE6\xAD\xA6\xE5\x99\xA8\xE5\x8D\xA1\xE7\xBC\xA9\xE6\x94\xBE"), g_engfuncs.pfnGetCvarFloat ? g_engfuncs.pfnGetCvarFloat("sdiv_wpn_scale") : 1.0f, 0.65f, 1.50f, 0.05f, "%.2fx");
            rml += "</div>";

            // Card 6: 拾取提示 (Grouped together with Weapon Selector in 战斗 HUD!)
            rml += "<div class=\"cfg-group\"><div class=\"cfg-group-hdr\">" + TrStr("grp.pickup", "\xE6\x8B\xBE\xE5\x8F\x96\xE6\x8F\x90\xE7\xA4\xBA (Wpn/Item Pickup)") + "</div>";
            rml += MakeToggleRow("sdiv_pickup", Tr("lbl.pickup_en", "\xE6\x8B\xBE\xE5\x8F\x96\xE6\x8F\x90\xE7\xA4\xBA\xE6\x8E\xA5\xE7\xAE\xA1"), IsPickupFeedEnabled());
            rml += MakeSliderRow("sdiv_pickup_scale", Tr("lbl.pickup_scale", "\xE6\x8B\xBE\xE5\x8F\x96\xE6\x8F\x90\xE7\xA4\xBA\xE7\xBC\xA9\xE6\x94\xBE"), g_engfuncs.pfnGetCvarFloat ? g_engfuncs.pfnGetCvarFloat("sdiv_pickup_scale") : 1.0f, 0.65f, 1.50f, 0.05f, "%.2fx");
            rml += "</div>";
        } else if (activeTab_ == 1) {
            // Card 1: 雷达小地图
            rml += "<div class=\"cfg-group\"><div class=\"cfg-group-hdr\">" + TrStr("grp.minimap", "\xE9\x9B\xB7\xE8\xBE\xBE\xE5\xB0\x8F\xE5\x9C\xB0\xE5\x9B\xBE") + "</div>";
            rml += MakeToggleRow("sdiv_minimap", Tr("lbl.minimap_en", "\xE5\x9C\x86\xE5\xBD\xA2\xE5\xB0\x8F\xE5\x9C\xB0\xE5\x9B\xBE"), IsMinimapEnabled());
            rml += MakeToggleRow("sdiv_minimap_lidar", Tr("lbl.minimap_lidar", "\xE5\xB0\x8F\xE5\x9C\xB0\xE5\x9B\xBE\xE5\xA2\x99\xE5\xA3\x81\xE8\xBD\xAE\xE5\xBB\x93"), IsMinimapLidarEnabled());
            {
                int rPreset = GetMinimapRangePreset();
                const char* rLabels[3] = {"25m", "40m", "60m"};
                rml += "<div class=\"cfg-section-title\">" + TrStr("lbl.minimap_range", "\xE9\x9B\xB7\xE8\xBE\xBE\xE4\xBE\xA6\xE6\xB5\x8B\xE5\x8D\x8A\xE5\xBE\x84") + "</div><div class=\"cfg-btn-row\">";
                for (int i = 0; i < 3; ++i) {
                    rml += (rPreset == i) ? "<div class=\"cfg-chip-btn active\" data-act=\"set:sdiv_minimap_range:" : "<div class=\"cfg-chip-btn\" data-act=\"set:sdiv_minimap_range:";
                    rml += std::to_string(i) + "\">" + std::string(rLabels[i]) + "</div>";
                }
                rml += "</div>";
            }
            rml += MakeSliderRow("sdiv_minimap_lidar_alpha", Tr("lbl.minimap_lidar_alpha", "\xE9\x9B\xB7\xE8\xBE\xBE\xE5\xA2\x99\xE5\xA3\x81\xE4\xBA\xAE\xE5\xBA\xA6"), GetMinimapLidarAlpha(), 0.25f, 1.50f, 0.05f, "%.2f");
            rml += MakeSliderRow("sdiv_minimap_scale", Tr("lbl.minimap_scale", "\xE5\xB0\x8F\xE5\x9C\xB0\xE5\x9B\xBE\xE7\xBC\xA9\xE6\x94\xBE"), g_engfuncs.pfnGetCvarFloat ? g_engfuncs.pfnGetCvarFloat("sdiv_minimap_scale") : 1.0f, 0.65f, 1.50f, 0.05f, "%.2fx");
            rml += "</div>";

            // Card 2: 队友列表 (2D 小队栏)
            rml += "<div class=\"cfg-group\"><div class=\"cfg-group-hdr\">" + TrStr("grp.squad2d", "\xE9\x98\x9F\xE5\x8F\x8B\xE5\x88\x97\xE8\xA1\xA8 (2D \xE5\xB0\x8F\xE9\x98\x9F\xE6\xA0\x8F)") + "</div>";
            rml += MakeToggleRow("sdiv_squad_2d", Tr("lbl.squad2d_en", "\xE5\x8F\xB3\xE4\xB8\x8B\xE8\xA7\x92\xE9\x98\x9F\xE5\x8F\x8B\xE5\x88\x97\xE8\xA1\xA8"), IsSquad2dEnabled());
            rml += MakeSliderRow("sdiv_squad_max", Tr("lbl.squad_max", "\xE6\x9C\x80\xE5\xA4\x9A\xE6\x98\xBE\xE7\xA4\xBA\xE4\xBA\xBA\xE6\x95\xB0"), static_cast<float>(GetSquadMaxCount()), 0.0f, 32.0f, 1.0f, Tr("fmt.players", "%.0f \xE4\xBA\xBA"));
            rml += MakeSliderRow("sdiv_squad_scale", Tr("lbl.squad_scale", "\xE9\x98\x9F\xE5\x8F\x8B\xE5\x88\x97\xE8\xA1\xA8\xE7\xBC\xA9\xE6\x94\xBE"), g_engfuncs.pfnGetCvarFloat ? g_engfuncs.pfnGetCvarFloat("sdiv_squad_scale") : 1.0f, 0.65f, 1.50f, 0.05f, "%.2fx");
            rml += "</div>";

            // Card 3: 3D 队友名牌与 PvP
            rml += "<div class=\"cfg-group\"><div class=\"cfg-group-hdr\">" + TrStr("grp.squad3d", "3D \xE9\x98\x9F\xE5\x8F\x8B\xE5\x90\x8D\xE7\x89\x8C\xE4\xB8\x8E PvP") + "</div>";
            rml += MakeToggleRow("sdiv_squad_3d", Tr("lbl.squad3d_en", "\xE9\x98\x9F\xE5\x8F\x8B\xE5\xA4\xB4\xE9\xA1\xB6 3D \xE5\x90\x8D\xE7\x89\x8C"), IsSquad3dEnabled());
            rml += MakeToggleRow("sdiv_pvp_rogue", Tr("lbl.pvp_rogue", "PvP \xE6\x95\x8C\xE5\xAF\xB9\xE7\xBA\xA2\xE6\xA0\x87\xE5\x90\x8D\xE7\x89\x8C"), IsPvpRogueEnabled());
            {
                int wm = GetTm3dWallMode();
                const char* wmLabels[3] = {
                    Tr("tm3d.w0", "\xE4\xBB\x85\xE5\x8F\xAF\xE8\xA7\x81"),
                    Tr("tm3d.w1", "\xE5\xA2\x99\xE5\x90\x8E\xE7\xB4\xA7\xE5\x87\x91\xE6\xA0\x87"),
                    Tr("tm3d.w2", "\xE5\x85\xA8\xE7\xA8\x8B\xE5\xAE\x8C\xE6\x95\xB4")
                };
                rml += "<div class=\"cfg-section-title\">" + TrStr("lbl.tm3d_wall", "\xE5\xA2\x99\xE5\x90\x8E\xE6\x98\xBE\xE7\xA4\xBA\xE6\xA8\xA1\xE5\xBC\x8F") + "</div><div class=\"cfg-btn-row\">";
                for (int i = 0; i < 3; ++i) {
                    rml += (wm == i) ? "<div class=\"cfg-chip-btn active\" data-act=\"set:sdiv_tm3d_wall:" : "<div class=\"cfg-chip-btn\" data-act=\"set:sdiv_tm3d_wall:";
                    rml += std::to_string(i) + "\">" + std::string(wmLabels[i]) + "</div>";
                }
                rml += "</div>";

                int dm = GetTm3dDistMode();
                const char* dmLabels[3] = {
                    Tr("tm3d.d0", "\xE4\xBB\x85\xE5\xA2\x99\xE5\x90\x8E"),
                    Tr("tm3d.d1", "\xE5\xA7\x8B\xE7\xBB\x88\xE6\x98\xBE\xE7\xA4\xBA"),
                    Tr("tm3d.d2", "\xE4\xB8\x8D\xE6\x98\xBE\xE7\xA4\xBA")
                };
                rml += "<div class=\"cfg-section-title\">" + TrStr("lbl.tm3d_dist", "\xE8\xB7\x9D\xE7\xA6\xBB\xE6\x98\xBE\xE7\xA4\xBA") + "</div><div class=\"cfg-btn-row\">";
                for (int i = 0; i < 3; ++i) {
                    rml += (dm == i) ? "<div class=\"cfg-chip-btn active\" data-act=\"set:sdiv_tm3d_dist_mode:" : "<div class=\"cfg-chip-btn\" data-act=\"set:sdiv_tm3d_dist_mode:";
                    rml += std::to_string(i) + "\">" + std::string(dmLabels[i]) + "</div>";
                }
                rml += "</div>";
            }
            rml += MakeToggleRow("sdiv_tm3d_bars", Tr("lbl.tm3d_bars", "\xE6\x98\xBE\xE7\xA4\xBA\xE5\xA4\xB4\xE9\xA1\xB6\xE8\xA1\x80\xE7\x94\xB2\xE6\x9D\xA1"), IsTm3dBarsEnabled());
            rml += MakeToggleRow("sdiv_tm3d_diamond", Tr("lbl.tm3d_diamond", "\xE6\x98\xBE\xE7\xA4\xBA\xE5\xB0\x8F\xE9\x98\x9F\xE8\x89\xB2\xE8\x8F\xB1\xE5\xBD\xA2"), IsTm3dDiamondEnabled());
            rml += MakeToggleRow("sdiv_tm3d_stack", Tr("lbl.tm3d_stack", "\xE9\x87\x8D\xE5\x8F\xA0\xE8\x87\xAA\xE5\x8A\xA8\xE7\xAB\x96\xE5\x90\x91\xE6\x8E\x92\xE5\x88\x97"), IsTm3dStackEnabled());
            rml += MakeSliderRow("sdiv_tm3d_max", Tr("lbl.tm3d_max", "\xE6\x9C\x80\xE5\xA4\x9A\xE5\x90\x8C\xE5\xB1\x8F\xE5\x90\x8D\xE7\x89\x8C\xE6\x95\xB0"), static_cast<float>(GetTm3dMaxCount()), 1.0f, 16.0f, 1.0f, Tr("fmt.players", "%.0f \xE4\xBA\xBA"));
            rml += MakeSliderRow("sdiv_tm3d_range", Tr("lbl.tm3d_range", "\xE5\x90\x8D\xE7\x89\x8C\xE7\x94\x9F\xE6\x95\x88\xE8\x8C\x83\xE5\x9B\xB4 (200=\xE4\xB8\x8D\xE9\x99\x90)"), GetTm3dRangeMeters(), 15.0f, 200.0f, 5.0f, "%.0f m");
            rml += MakeSliderRow("sdiv_tm3d_scale", Tr("lbl.tm3d_scale", "3D \xE5\x90\x8D\xE7\x89\x8C\xE7\xBC\xA9\xE6\x94\xBE"), GetTm3dScale(), 0.70f, 1.50f, 0.05f, "%.2fx");
            rml += MakeSliderRow("sdiv_tm3d_alpha", Tr("lbl.tm3d_alpha", "3D \xE5\x90\x8D\xE7\x89\x8C\xE9\x80\x8F\xE6\x98\x8E\xE5\xBA\xA6"), GetTm3dAlpha(), 0.35f, 1.00f, 0.05f, "%.2f");
            rml += MakeSliderRow("sdiv_tm3d_height", Tr("lbl.tm3d_height", "3D \xE5\x90\x8D\xE7\x89\x8C\xE9\xAB\x98\xE5\xBA\xA6\xE5\x81\x8F\xE7\xA7\xBB"), GetTm3dHeightPx(), -10.0f, 36.0f, 2.0f, "%.0f px");
            rml += "</div>";

            // Card 4: 队友描边透视 (MetaHookSv Renderer.dll 后处理描边系统)
            rml += "<div class=\"cfg-group\"><div class=\"cfg-group-hdr\">" + TrStr("grp.glow", "\xE9\x98\x9F\xE5\x8F\x8B\xE6\x8F\x8F\xE8\xBE\xB9\xE9\x80\x8F\xE8\xA7\x86 (\xE9\x9C\x80 Renderer)") + "</div>";
            rml += MakeToggleRow("sdiv_ally_glow", Tr("lbl.glow_en", "\xE9\x98\x9F\xE5\x8F\x8B\xE6\x8F\x8F\xE8\xBE\xB9\xE9\x80\x8F\xE8\xA7\x86"), IsAllyGlowEnabled());
            {
                int gm = GetAllyGlowMode();
                const char* gmLabels[3] = {
                    Tr("glow.m0", "\xE4\xBB\x85\xE5\xA2\x99\xE5\x90\x8E\xE9\x80\x8F\xE8\xA7\x86"),
                    Tr("glow.m1", "\xE5\x85\xA8\xE7\xA8\x8B\xE9\x80\x8F\xE8\xA7\x86"),
                    Tr("glow.m2", "\xE4\xBB\x85\xE5\x8F\xAF\xE8\xA7\x81\xE6\x8F\x8F\xE8\xBE\xB9")
                };
                rml += "<div class=\"cfg-section-title\">" + TrStr("lbl.glow_mode", "\xE6\x8F\x8F\xE8\xBE\xB9\xE6\xA8\xA1\xE5\xBC\x8F") + "</div><div class=\"cfg-btn-row\">";
                for (int i = 0; i < 3; ++i) {
                    rml += (gm == i) ? "<div class=\"cfg-chip-btn active\" data-act=\"set:sdiv_ally_glow_mode:" : "<div class=\"cfg-chip-btn\" data-act=\"set:sdiv_ally_glow_mode:";
                    rml += std::to_string(i) + "\">" + std::string(gmLabels[i]) + "</div>";
                }
                rml += "</div>";

                int gc = GetAllyGlowColorMode();
                const char* gcLabels[3] = {
                    Tr("glow.c0", "\xE5\xB0\x8F\xE9\x98\x9F\xE5\x8C\xBA\xE5\x88\x86\xE8\x89\xB2"),
                    Tr("glow.c1", "\xE5\x8F\x8B\xE5\x86\x9B\xE9\x9D\x92"),
                    Tr("glow.c2", "\xE5\x85\xA8\xE5\xA2\x83\xE6\xA9\x99")
                };
                rml += "<div class=\"cfg-section-title\">" + TrStr("lbl.glow_color", "\xE5\xB0\x8F\xE9\x98\x9F\xE8\x8F\xB1\xE5\xBD\xA2\xE4\xB8\x8E\xE6\x8F\x8F\xE8\xBE\xB9\xE9\x85\x8D\xE8\x89\xB2") + "</div><div class=\"cfg-btn-row\">";
                for (int i = 0; i < 3; ++i) {
                    rml += (gc == i) ? "<div class=\"cfg-chip-btn active\" data-act=\"set:sdiv_ally_glow_color:" : "<div class=\"cfg-chip-btn\" data-act=\"set:sdiv_ally_glow_color:";
                    rml += std::to_string(i) + "\">" + std::string(gcLabels[i]) + "</div>";
                }
                rml += "</div>";
            }
            rml += MakeSliderRow("sdiv_ally_glow_dist", Tr("lbl.glow_dist", "\xE6\x8F\x8F\xE8\xBE\xB9\xE7\x94\x9F\xE6\x95\x88\xE8\x8C\x83\xE5\x9B\xB4 (200=\xE4\xB8\x8D\xE9\x99\x90)"), GetAllyGlowMaxDistMeters(), 10.0f, 200.0f, 10.0f, "%.0f m");
            rml += MakeSliderRow("sdiv_ally_glow_thick", Tr("lbl.glow_thick", "\xE6\x8F\x8F\xE8\xBE\xB9\xE7\xB2\x97\xE7\xBB\x86"), GetAllyGlowThick(), 4.0f, 32.0f, 2.0f, "%.0f");
            rml += "</div>";

            // Card 5: 聊天框 (SayText / HUD_PRINTTALK)
            rml += "<div class=\"cfg-group\"><div class=\"cfg-group-hdr\">" + TrStr("grp.chat", "\xE8\x81\x8A\xE5\xA4\xA9\xE6\xA1\x86 (SayText)") + "</div>";
            rml += MakeToggleRow("sdiv_chat", Tr("lbl.chat_en", "\xE8\x81\x8A\xE5\xA4\xA9\xE6\xA1\x86\xE6\x8E\xA5\xE7\xAE\xA1"), IsChatEnabled());
            {
                int cTab = SystemUiRouter::Instance().GetChatTab();
                const char* ctLabels[3] = {
                    Tr("chat.tab.all", "\xE5\x85\xA8\xE9\x83\xA8"),
                    Tr("chat.tab.player", "\xE7\x8E\xA9\xE5\xAE\xB6"),
                    Tr("chat.tab.sys", "\xE7\xB3\xBB\xE7\xBB\x9F")
                };
                rml += "<div class=\"cfg-section-title\">" + TrStr("lbl.chat_tab", "\xE9\xA2\x91\xE9\x81\x93\xE7\xAD\x9B\xE9\x80\x89") + "</div><div class=\"cfg-btn-row\">";
                for (int i = 0; i < 3; ++i) {
                    rml += (cTab == i) ? "<div class=\"cfg-chip-btn active\" data-act=\"chattab:" : "<div class=\"cfg-chip-btn\" data-act=\"chattab:";
                    rml += std::to_string(i) + "\">" + std::string(ctLabels[i]) + "</div>";
                }
                rml += "</div>";

                int cIdle = GetChatIdleStyle();
                const char* ciLabels[2] = {
                    Tr("chat.idle.0", "\xE6\x97\xA0\xE6\xA1\x86\xE9\x80\x8F\xE6\x98\x8E"),
                    Tr("chat.idle.1", "\xE5\xB8\xB8\xE9\xA9\xBB\xE5\xBE\xAE\xE7\xA3\xA8\xE7\xA0\x82")
                };
                rml += "<div class=\"cfg-section-title\">" + TrStr("lbl.chat_idle", "\xE6\x88\x98\xE6\x96\x97\xE5\xB8\xB8\xE6\x80\x81\xE5\xBA\x95\xE6\xA1\x86") + "</div><div class=\"cfg-btn-row\">";
                for (int i = 0; i < 2; ++i) {
                    rml += (cIdle == i) ? "<div class=\"cfg-chip-btn active\" data-act=\"set:sdiv_chat_idle_style:" : "<div class=\"cfg-chip-btn\" data-act=\"set:sdiv_chat_idle_style:";
                    rml += std::to_string(i) + "\">" + std::string(ciLabels[i]) + "</div>";
                }
                rml += "</div>";

                int cTime = GetChatTimeMode();
                const char* tmLabels[3] = {
                    Tr("chat.time.0", "\xE5\x85\xB3\xE9\x97\xAD"),
                    Tr("chat.time.1", "\xE4\xBB\x85\xE5\xB1\x95\xE5\xBC\x80\xE6\x97\xB6"),
                    Tr("chat.time.2", "\xE5\xA7\x8B\xE7\xBB\x88\xE6\x98\xBE\xE7\xA4\xBA")
                };
                rml += "<div class=\"cfg-section-title\">" + TrStr("lbl.chat_time", "\xE6\x97\xB6\xE9\x97\xB4\xE6\x88\xB3 [HH:MM]") + "</div><div class=\"cfg-btn-row\">";
                for (int i = 0; i < 3; ++i) {
                    rml += (cTime == i) ? "<div class=\"cfg-chip-btn active\" data-act=\"set:sdiv_chat_time:" : "<div class=\"cfg-chip-btn\" data-act=\"set:sdiv_chat_time:";
                    rml += std::to_string(i) + "\">" + std::string(tmLabels[i]) + "</div>";
                }
                rml += "</div>";
            }
            rml += MakeToggleRow("sdiv_chat_chan", Tr("lbl.chat_chan", "\xE6\x98\xBE\xE7\xA4\xBA\xE9\xA2\x91\xE9\x81\x93\xE6\xA0\x87\xE7\xAD\xBE ([\xE5\x85\xA8\xE5\xB1\x80]/[\xE7\xB3\xBB\xE7\xBB\x9F])"), IsChatChanEnabled());
            rml += MakeToggleRow("sdiv_chat_diamond", Tr("lbl.chat_diamond", "\xE6\x98\xBE\xE7\xA4\xBA\xE5\xB0\x8F\xE9\x98\x9F\xE5\x90\x8C\xE8\x89\xB2\xE8\x8F\xB1\xE5\xBD\xA2"), IsChatDiamondEnabled());
            rml += MakeSliderRow("sdiv_chat_lines", Tr("lbl.chat_lines", "\xE6\x9C\x80\xE5\xA4\xA7\xE5\x8F\xAF\xE8\xA7\x81\xE8\xA1\x8C\xE6\x95\xB0"), static_cast<float>(GetChatMaxLines()), 4.0f, 12.0f, 1.0f, Tr("fmt.lines", "%.0f \xE8\xA1\x8C"));
            rml += MakeSliderRow("sdiv_chat_fade", Tr("lbl.chat_fade", "\xE6\xB6\x88\xE6\x81\xAF\xE6\xB7\xA1\xE5\x87\xBA\xE6\x97\xB6\xE9\x95\xBF (30=\xE5\xB8\xB8\xE9\xA9\xBB)"), GetChatFadeSec(), 5.0f, 30.0f, 1.0f, "%.0f s");
            rml += MakeSliderRow("sdiv_chat_width", Tr("lbl.chat_width", "\xE8\x81\x8A\xE5\xA4\xA9\xE6\xA1\x86\xE5\xAE\xBD\xE5\xBA\xA6"), GetChatWidthDp(), 320.0f, 640.0f, 10.0f, "%.0f dp");
            rml += MakeSliderRow("sdiv_chat_font", Tr("lbl.chat_font", "\xE6\xAD\xA3\xE6\x96\x87\xE5\xAD\x97\xE5\x8F\xB7"), GetChatFontDp(), 13.0f, 24.0f, 1.0f, "%.0f dp");
            rml += MakeSliderRow("sdiv_chat_alpha", Tr("lbl.chat_alpha", "\xE5\xB1\x95\xE5\xBC\x80\xE6\x80\x81\xE5\xBA\x95\xE6\xA1\x86\xE4\xB8\x8D\xE9\x80\x8F\xE6\x98\x8E\xE5\xBA\xA6"), GetChatAlpha(), 0.25f, 0.90f, 0.05f, "%.2f");
            rml += MakeSliderRow("sdiv_chat_scale", Tr("lbl.chat_scale", "\xE8\x81\x8A\xE5\xA4\xA9\xE6\xA1\x86\xE7\xBC\xA9\xE6\x94\xBE"), g_engfuncs.pfnGetCvarFloat ? g_engfuncs.pfnGetCvarFloat("sdiv_chat_scale") : 1.10f, 0.75f, 1.60f, 0.05f, "%.2fx");
            rml += "</div>";

            // Card 6: 菜单 (CTextMenu)
            rml += "<div class=\"cfg-group\"><div class=\"cfg-group-hdr\">" + TrStr("grp.tmenu", "\xE8\x8F\x9C\xE5\x8D\x95 (CTextMenu)") + "</div>";
            rml += MakeToggleRow("sdiv_textmenu", Tr("lbl.tmenu_en", "\xE8\x8F\x9C\xE5\x8D\x95\xE6\x8E\xA5\xE7\xAE\xA1"), IsTextMenuEnabled());
            {
                int ms = GetTextMenuStyle();
                const char* mLabels[2] = {
                    Tr("tmenu.s0", "2D \xE5\x88\x97\xE8\xA1\xA8"),
                    Tr("tmenu.s1", "3D \xE6\x98\xBE\xE7\xA4\xBA")
                };
                rml += "<div class=\"cfg-section-title\">" + TrStr("lbl.tmenu_style", "\xE8\x8F\x9C\xE5\x8D\x95\xE6\xA0\xB7\xE5\xBC\x8F") + "</div><div class=\"cfg-btn-row\">";
                for (int i = 0; i < 2; ++i) {
                    rml += (ms == i) ? "<div class=\"cfg-chip-btn active\" data-act=\"set:sdiv_menu_style:" : "<div class=\"cfg-chip-btn\" data-act=\"set:sdiv_menu_style:";
                    rml += std::to_string(i) + "\">" + std::string(mLabels[i]) + "</div>";
                }
                rml += "</div>";
            }
            rml += MakeSliderRow("sdiv_menu_scale", Tr("lbl.tmenu_scale", "\xE8\x8F\x9C\xE5\x8D\x95\xE6\xA0\xB7\xE5\xBC\x8F\xE7\xBC\xA9\xE6\x94\xBE"), g_engfuncs.pfnGetCvarFloat ? g_engfuncs.pfnGetCvarFloat("sdiv_menu_scale") : 1.0f, 0.65f, 1.50f, 0.05f, "%.2fx");
            rml += "</div>";

            // Card 7: 通知文本 (HUD_PRINTNOTIFY)
            rml += "<div class=\"cfg-group\"><div class=\"cfg-group-hdr\">" + TrStr("grp.notify", "\xE9\x80\x9A\xE7\x9F\xA5\xE6\x96\x87\xE6\x9C\xAC (HUD_PRINTNOTIFY)") + "</div>";
            rml += MakeToggleRow("sdiv_notify", Tr("lbl.notify_en", "\xE9\x80\x9A\xE7\x9F\xA5\xE6\x96\x87\xE6\x9C\xAC\xE6\x8E\xA5\xE7\xAE\xA1"), IsNotifyEnabled());
            {
                int ns = GetNotifyStyle();
                const char* nLabels[2] = {
                    Tr("notify.s0", "\xE6\xA0\x87\xE5\x87\x86"),
                    Tr("notify.s1", "\xE7\xB4\xA7\xE5\x87\x91")
                };
                rml += "<div class=\"cfg-section-title\">" + TrStr("lbl.notify_style", "\xE9\x80\x9A\xE7\x9F\xA5\xE6\x96\x87\xE6\x9C\xAC\xE6\xA0\xB7\xE5\xBC\x8F") + "</div><div class=\"cfg-btn-row\">";
                for (int i = 0; i < 2; ++i) {
                    rml += (ns == i) ? "<div class=\"cfg-chip-btn active\" data-act=\"set:sdiv_notify_style:" : "<div class=\"cfg-chip-btn\" data-act=\"set:sdiv_notify_style:";
                    rml += std::to_string(i) + "\">" + std::string(nLabels[i]) + "</div>";
                }
                rml += "</div>";
            }
            rml += MakeSliderRow("sdiv_rail_scale", Tr("lbl.rail_scale", "\xE4\xBF\xA1\xE6\x81\xAF\xE4\xB8\x8E\xE9\x80\x9A\xE7\x9F\xA5\xE6\xA0\x8F\xE7\xBC\xA9\xE6\x94\xBE"), g_engfuncs.pfnGetCvarFloat ? g_engfuncs.pfnGetCvarFloat("sdiv_rail_scale") : 1.0f, 0.65f, 1.50f, 0.05f, "%.2fx");
            rml += "</div>";

            // Card 8: 居中文本 (HUD_PRINTCENTER)
            rml += "<div class=\"cfg-group\"><div class=\"cfg-group-hdr\">" + TrStr("grp.center", "\xE5\xB1\x85\xE4\xB8\xAD\xE6\x96\x87\xE6\x9C\xAC (HUD_PRINTCENTER)") + "</div>";
            rml += MakeToggleRow("sdiv_center", Tr("lbl.center_en", "\xE5\xB1\x85\xE4\xB8\xAD\xE6\x96\x87\xE6\x9C\xAC\xE6\x8E\xA5\xE7\xAE\xA1"), IsCenterPrintEnabled());
            {
                int cs = GetCenterPrintStyle();
                const char* cLabels[2] = {
                    Tr("center.s0", "\xE5\x8F\x8C\xE7\xBA\xBF\xE6\x89\xAB\xE5\x85\x89"),
                    Tr("center.s1", "\xE6\x9E\x81\xE7\xAE\x80\xE6\x8A\x95\xE5\xBD\xB1")
                };
                rml += "<div class=\"cfg-section-title\">" + TrStr("lbl.center_style", "\xE5\xB1\x85\xE4\xB8\xAD\xE6\x96\x87\xE6\x9C\xAC\xE6\xA0\xB7\xE5\xBC\x8F") + "</div><div class=\"cfg-btn-row\">";
                for (int i = 0; i < 2; ++i) {
                    rml += (cs == i) ? "<div class=\"cfg-chip-btn active\" data-act=\"set:sdiv_center_style:" : "<div class=\"cfg-chip-btn\" data-act=\"set:sdiv_center_style:";
                    rml += std::to_string(i) + "\">" + std::string(cLabels[i]) + "</div>";
                }
                rml += "</div>";
            }
            rml += MakeSliderRow("sdiv_center_scale", Tr("lbl.center_scale", "\xE5\xB1\x85\xE4\xB8\xAD\xE6\x96\x87\xE6\x9C\xAC\xE7\xBC\xA9\xE6\x94\xBE"), g_engfuncs.pfnGetCvarFloat ? g_engfuncs.pfnGetCvarFloat("sdiv_center_scale") : 1.0f, 0.65f, 1.50f, 0.05f, "%.2fx");
            rml += "</div>";

            // Card 9: 地图文本 (Game_text)
            rml += "<div class=\"cfg-group\"><div class=\"cfg-group-hdr\">" + TrStr("grp.isac", "\xE5\x9C\xB0\xE5\x9B\xBE\xE6\x96\x87\xE6\x9C\xAC (Game_text)") + "</div>";
            rml += MakeToggleRow("sdiv_isac", Tr("lbl.isac_en", "\xE5\x9C\xB0\xE5\x9B\xBE\xE6\x96\x87\xE6\x9C\xAC\xE6\x8E\xA5\xE7\xAE\xA1"), IsIsacEnabled());
            rml += MakeSliderRow("sdiv_isac_scale", Tr("lbl.isac_scale", "\xE5\x9C\xB0\xE5\x9B\xBE\xE6\x96\x87\xE6\x9C\xAC\xE7\xBC\xA9\xE6\x94\xBE"), g_engfuncs.pfnGetCvarFloat ? g_engfuncs.pfnGetCvarFloat("sdiv_isac_scale") : 1.0f, 0.65f, 1.50f, 0.05f, "%.2fx");
            rml += "</div>";

            // Card 10: 目标信息显示 (Players/NPC/Breakables)
            rml += "<div class=\"cfg-group\"><div class=\"cfg-group-hdr\">" + TrStr("grp.target", "\xE7\x9B\xAE\xE6\xA0\x87\xE4\xBF\xA1\xE6\x81\xAF\xE6\x98\xBE\xE7\xA4\xBA (Players/NPC/Breakables)") + "</div>";
            {
                int tmMode = GetTargetInfoMode();
                rml += "<div class=\"cfg-section-title\">" + TrStr("lbl.target_mode", "\xE6\x98\xBE\xE7\xA4\xBA\xE6\xA8\xA1\xE5\xBC\x8F") + "</div><div class=\"cfg-btn-row\">";
                const char* tmLabels[3] = {
                    Tr("tgt.m0", "\xE5\x8E\x9F\xE7\x89\x88\xE6\xA0\xB7\xE5\xBC\x8F"),
                    Tr("tgt.m1", "\xE5\x85\xA8\xE5\xA2\x83\xE6\xA0\xB7\xE5\xBC\x8F"),
                    Tr("tgt.m2", "\xE5\xAE\x8C\xE5\x85\xA8\xE9\x9A\x90\xE8\x97\x8F")
                };
                for (int i = 0; i < 3; ++i) {
                    rml += (tmMode == i) ? "<div class=\"cfg-chip-btn active\" data-act=\"tmode:" : "<div class=\"cfg-chip-btn\" data-act=\"tmode:";
                    rml += std::to_string(i) + "\">" + std::string(tmLabels[i]) + "</div>";
                }
                rml += "</div>";

                int tPos = GetTargetInfoPos();
                rml += "<div class=\"cfg-section-title\">" + TrStr("lbl.target_pos", "\xE6\x98\xBE\xE7\xA4\xBA\xE4\xBD\x8D\xE7\xBD\xAE") + "</div><div class=\"cfg-btn-row tight\">";
                const char* tpLabels[4] = {
                    Tr("tgt.p0", "\xE4\xB8\xBB HUD \xE4\xB8\x8A\xE6\x96\xB9"),
                    Tr("tgt.p1", "\xE4\xB8\xBB HUD \xE5\xB7\xA6\xE4\xBE\xA7"),
                    Tr("tgt.p2", "\xE4\xB8\xBB HUD \xE5\x8F\xB3\xE4\xBE\xA7"),
                    Tr("tgt.p3", "\xE5\xB7\xA6\xE4\xB8\x8A\xE5\xB0\x8F\xE5\x9C\xB0\xE5\x9B\xBE\xE6\xA0\x8F")
                };
                for (int i = 0; i < 2; ++i) {
                    rml += (tPos == i) ? "<div class=\"cfg-chip-btn active\" data-act=\"set:sdiv_target_pos:" : "<div class=\"cfg-chip-btn\" data-act=\"set:sdiv_target_pos:";
                    rml += std::to_string(i) + "\">" + std::string(tpLabels[i]) + "</div>";
                }
                rml += "</div><div class=\"cfg-btn-row\">";
                for (int i = 2; i < 4; ++i) {
                    rml += (tPos == i) ? "<div class=\"cfg-chip-btn active\" data-act=\"set:sdiv_target_pos:" : "<div class=\"cfg-chip-btn\" data-act=\"set:sdiv_target_pos:";
                    rml += std::to_string(i) + "\">" + std::string(tpLabels[i]) + "</div>";
                }
                rml += "</div>";

                int tStyle = GetTargetInfoStyle();
                rml += "<div class=\"cfg-section-title\">" + TrStr("lbl.target_style", "\xE7\x9B\xAE\xE6\xA0\x87\xE5\x8D\xA1\xE7\x89\x87\xE6\xA0\xB7\xE5\xBC\x8F") + "</div><div class=\"cfg-btn-row\">";
                const char* tsLabels[2] = {
                    Tr("tgt.s0", "\xE6\x88\x98\xE6\x9C\xAF\xE6\xA1\xA3\xE6\xA1\x88"),
                    Tr("tgt.s1", "\xE9\x95\x9C\xE5\x83\x8F\xE5\x89\xAF\xE7\xBF\xBC")
                };
                for (int i = 0; i < 2; ++i) {
                    rml += (tStyle == i) ? "<div class=\"cfg-chip-btn active\" data-act=\"set:sdiv_target_style:" : "<div class=\"cfg-chip-btn\" data-act=\"set:sdiv_target_style:";
                    rml += std::to_string(i) + "\">" + std::string(tsLabels[i]) + "</div>";
                }
                rml += "</div>";
            }
            rml += "</div>";

            // Card 11: 投票系统 (VoteMenu)
            rml += "<div class=\"cfg-group\"><div class=\"cfg-group-hdr\">" + TrStr("grp.vote", "\xE6\x8A\x95\xE7\xA5\xA8\xE7\xB3\xBB\xE7\xBB\x9F (VoteMenu)") + "</div>";
            rml += MakeToggleRow("sdiv_vote", Tr("lbl.vote_en", "\xE6\x8A\x95\xE7\xA5\xA8\xE5\xBC\xB9\xE7\xAA\x97\xE6\x8E\xA5\xE7\xAE\xA1"), IsVoteEnabled());
            rml += MakeSliderRow("sdiv_vote_scale", Tr("lbl.vote_scale", "\xE6\x8A\x95\xE7\xA5\xA8\xE5\xBC\xB9\xE7\xAA\x97\xE7\xBC\xA9\xE6\x94\xBE"), g_engfuncs.pfnGetCvarFloat ? g_engfuncs.pfnGetCvarFloat("sdiv_vote_scale") : 1.0f, 0.65f, 1.50f, 0.05f, "%.2fx");
            rml += "</div>";

            // Card 12: 计分板 (Tab / +showscores)
            rml += "<div class=\"cfg-group\"><div class=\"cfg-group-hdr\">" + TrStr("grp.sb", "\xE8\xAE\xA1\xE5\x88\x86\xE6\x9D\xBF (Tab)") + "</div>";
            rml += MakeToggleRow("sdiv_scoreboard", Tr("lbl.sb_en", "\xE8\xAE\xA1\xE5\x88\x86\xE6\x9D\xBF\xE6\x8E\xA5\xE7\xAE\xA1"), IsScoreboardEnabled());
            rml += MakeToggleRow("sdiv_sb_avatar", Tr("lbl.sb_avatar", "\xE6\x98\xBE\xE7\xA4\xBA Steam \xE5\xA4\xB4\xE5\x83\x8F"), IsScoreboardAvatarEnabled());
            rml += MakeToggleRow("sdiv_sb_vitals", Tr("lbl.sb_vitals", "\xE6\x98\xBE\xE7\xA4\xBA HP / AP \xE5\x88\x97"), IsScoreboardVitalsEnabled());
            rml += MakeToggleRow("sdiv_sb_loss", Tr("lbl.sb_loss", "\xE6\x98\xBE\xE7\xA4\xBA\xE4\xB8\xA2\xE5\x8C\x85\xE7\x8E\x87 (Loss)"), IsScoreboardLossEnabled());
            {
                int sidMode = GetScoreboardSteamIdMode();
                rml += "<div class=\"cfg-section-title\">" + TrStr("lbl.sb_sid", "\xE5\x86\x85\xE8\x81\x94 SteamID \xE5\x88\x97") + "</div><div class=\"cfg-btn-row\">";
                const char* sidLabels[3] = {Tr("sb.sid.0", "\xE5\x85\xB3\xE9\x97\xAD"), "STEAM_0:X:Y", "SteamID64"};
                for (int i = 0; i < 3; ++i) {
                    rml += (sidMode == i) ? "<div class=\"cfg-chip-btn active\" data-act=\"set:sdiv_sb_steamid:" : "<div class=\"cfg-chip-btn\" data-act=\"set:sdiv_sb_steamid:";
                    rml += std::to_string(i) + "\">" + std::string(sidLabels[i]) + "</div>";
                }
                rml += "</div>";
            }
            rml += MakeSliderRow("sdiv_sb_scale", Tr("lbl.sb_scale", "\xE8\xAE\xA1\xE5\x88\x86\xE6\x9D\xBF\xE7\xBC\xA9\xE6\x94\xBE"), GetScoreboardScale(), 0.70f, 1.25f, 0.05f, "%.2fx");
            rml += "</div>";

            // Card 12c: 倒地与观战条 (AGENT DOWN / Spectator)
            rml += "<div class=\"cfg-group\"><div class=\"cfg-group-hdr\">" + TrStr("grp.spec_hud", "\xE5\x80\x92\xE5\x9C\xB0\xE4\xB8\x8E\xE8\xA7\x82\xE6\x88\x98\xE6\x9D\xA1 (AGENT DOWN)") + "</div>";
            rml += MakeToggleRow("sdiv_spec_hud", Tr("lbl.spec_hud_en", "\xE5\x80\x92\xE5\x9C\xB0\xE5\x8F\x8A\xE8\xA7\x82\xE6\x88\x98\xE6\x88\x98\xE6\x9C\xAF\xE6\x9D\xA1 (AGENT DOWN)"), IsSpecHudEnabled());
            rml += "</div>";

            // Card 12d: 3D 战场光效 (倒地医疗复活光环 / 掉落物品全境光柱)
            rml += "<div class=\"cfg-group\"><div class=\"cfg-group-hdr\">" + TrStr("grp.world_vfx", "3D \xE6\x88\x98\xE5\x9C\xBA\xE5\x85\x89\xE6\x95\x88 (\xE5\xA4\x8D\xE6\xB4\xBB\xE5\x85\x89\xE7\x8E\xAF / \xE6\x8E\x89\xE8\x90\xBD\xE5\x85\x89\xE6\x9F\xB1)") + "</div>";
            rml += MakeToggleRow("sdiv_revive_ring", Tr("lbl.revive_ring", "\xE5\x80\x92\xE5\x9C\xB0\xE9\x98\x9F\xE5\x8F\x8B 3D \xE5\xA4\x8D\xE6\xB4\xBB\xE5\x85\x89\xE7\x8E\xAF (\xE5\x8C\xBB\xE7\x96\x97\xE5\x8C\x85\xE5\xA1\xAB\xE5\x85\x85)"), IsReviveRingEnabled());
            rml += MakeToggleRow("sdiv_loot_beams", Tr("lbl.loot_beams", "\xE6\x8E\x89\xE8\x90\xBD\xE6\xAD\xA6\xE5\x99\xA8/\xE8\xA1\xA5\xE7\xBB\x99 3D \xE5\x85\x89\xE6\x9F\xB1"), IsLootBeamsEnabled());
            rml += MakeToggleRow("sdiv_loot_ammo", Tr("lbl.loot_ammo", "\xE6\x98\xBE\xE7\xA4\xBA\xE5\xBC\xB9\xE8\x8D\xAF\xE7\x9B\x92\xE7\x81\xB0\xE7\x99\xBD\xE5\x85\x89\xE6\x9F\xB1"), IsLootAmmoEnabled());
            rml += MakeToggleRow("sdiv_loot_badge", Tr("lbl.loot_badge", "\xE6\x98\xBE\xE7\xA4\xBA\xE5\x85\x89\xE6\x9F\xB1\xE5\x86\x85\xE6\x82\xAC\xE6\xB5\xAE\xE5\x88\x86\xE7\xB1\xBB\xE5\xBE\xBD\xE6\xA0\x87"), IsLootBadgeEnabled());
            rml += MakeSliderRow("sdiv_loot_width", Tr("lbl.loot_width", "\xE6\x8E\x89\xE8\x90\xBD\xE5\x85\x89\xE6\x9F\xB1\xE5\xAE\xBD\xE5\xBA\xA6"), GetLootBeamWidth(), 0.65f, 1.60f, 0.05f, "%.2fx");
            rml += MakeSliderRow("sdiv_loot_range", Tr("lbl.loot_range", "\xE6\x8E\x89\xE8\x90\xBD\xE5\x85\x89\xE6\x9F\xB1\xE5\x8F\xAF\xE8\xA7\x86\xE8\xB7\x9D\xE7\xA6\xBB"), GetLootBeamRangeMeters(), 8.0f, 45.0f, 1.0f, "%.0f m");
            rml += MakeSliderRow("sdiv_loot_alpha", Tr("lbl.loot_alpha", "\xE6\x8E\x89\xE8\x90\xBD\xE5\x85\x89\xE6\x9F\xB1\xE4\xBA\xAE\xE5\xBA\xA6"), GetLootBeamAlpha(), 0.25f, 1.00f, 0.05f, "%.2f");
            rml += "</div>";

            // Card 13: Ecco
            rml += "<div class=\"cfg-group\"><div class=\"cfg-group-hdr\">" + TrStr("grp.ecco", "Ecco") + "</div>";
            rml += MakeToggleRow("sdiv_ecco_credits", Tr("lbl.ecco_credits", "Ecco\xE9\x87\x91\xE9\x92\xB1\xE6\x98\xBE\xE7\xA4\xBA\xE6\x8E\xA5\xE7\xAE\xA1"), IsEccoCreditsEnabled());
            rml += "</div>";

            // Card 13b: 实用辅助 (QoL)
            rml += "<div class=\"cfg-group\"><div class=\"cfg-group-hdr\">" + TrStr("grp.qol", "\xE5\xAE\x9E\xE7\x94\xA8\xE8\xBE\x85\xE5\x8A\xA9 (QoL)") + "</div>";
            rml += MakeToggleRow("sdiv_spd_color", Tr("lbl.spd_color", "\xE9\x80\x9F\xE5\xBA\xA6\xE8\xAE\xA1\xE5\x8A\xA0\xE9\x80\x9F\xE5\x8A\xA8\xE6\x80\x81\xE5\x8F\x98\xE8\x89\xB2 (SPD)"), IsSpdColorEnabled());
            rml += MakeToggleRow("sdiv_autojump", Tr("lbl.autojump", "\xE8\x87\xAA\xE5\x8A\xA8\xE8\xBF\x9E\xE8\xB7\xB3 (\xE6\x8C\x89\xE4\xBD\x8F\xE7\xA9\xBA\xE6\xA0\xBC\xEF\xBC\x8C\xE8\xAF\xB7\xE9\x81\xB5\xE5\xAE\x88\xE6\x9C\x8D\xE8\xA7\x84)"), IsAutoJumpEnabled());
            rml += "</div>";

            // Card 14: 全局缩放
            rml += "<div class=\"cfg-group\"><div class=\"cfg-group-hdr\">" + TrStr("grp.global_scale", "\xE5\x85\xA8\xE5\xB1\x80\xE7\xBC\xA9\xE6\x94\xBE") + "</div>";
            rml += MakeSliderRow("sdiv_overlay_scale", Tr("lbl.overlay_scale", "\xE5\x85\xA8\xE5\xB1\x80\xE6\x80\xBB\xE5\x80\x8D\xE7\x8E\x87"), GetOverlayScale(), 0.70f, 1.40f, 0.05f, "%.2fx");
            rml += "</div>";
        } else if (activeTab_ == 2) {
            // Tab 2: 配置预览 (4 Named User Custom Presets + Pure Native Previews + Dev Tools & Safe Reset)
            rml += "<div class=\"cfg-group\"><div class=\"cfg-group-hdr\">" + TrStr("grp.presets", "\xE8\x87\xAA\xE5\xAE\x9A\xE4\xB9\x89\xE9\x85\x8D\xE7\xBD\xAE\xE6\x96\xB9\xE6\xA1\x88 (presets.ini)") + "</div>";
            for (int slot = 1; slot <= 4; ++slot) {
                const bool saved = HasUserPreset(slot);
                const std::string slotName = GetUserPresetName(slot);
                const bool isEdit = (editingPresetSlot_ == slot);
                rml += "<div class=\"preset-card\"><div class=\"preset-hdr\">";
                if (isEdit) {
                    rml += "<span class=\"preset-idx\">#" + std::to_string(slot) + "</span>";
                    rml += "<span class=\"preset-edit-box\">" + EscapeMenuRml(editingPresetBuf_) + "_</span>";
                    rml += "<div class=\"preset-mini-btn ok\" data-act=\"preset:rename_ok\">" + TrStr("preset.ok", "\xE7\xA1\xAE\xE5\xAE\x9A") + "</div>";
                    rml += "<div class=\"preset-mini-btn\" data-act=\"preset:rename_cancel\">" + TrStr("preset.cancel", "\xE5\x8F\x96\xE6\xB6\x88") + "</div>";
                } else {
                    rml += "<div class=\"preset-title-grp\"><span class=\"preset-idx\">#" + std::to_string(slot) + "</span>";
                    rml += "<span class=\"preset-name" + std::string(saved ? "" : " empty") + "\">" + EscapeMenuRml(slotName) + "</span></div>";
                    rml += "<div class=\"preset-mini-btn\" data-act=\"preset:rename:" + std::to_string(slot) + "\">" + TrStr("preset.rename", "\xE6\x94\xB9\xE5\x90\x8D") + "</div>";
                }
                rml += "</div><div class=\"cfg-btn-row tight\">";
                rml += "<div class=\"cfg-chip-btn\" data-act=\"preset:save:" + std::to_string(slot) + "\">" +
                       (saved ? TrStr("preset.overwrite", "\xE8\xA6\x86\xE7\x9B\x96\xE4\xBF\x9D\xE5\xAD\x98")
                              : TrStr("preset.save_cur", "\xE4\xBF\x9D\xE5\xAD\x98\xE5\xBD\x93\xE5\x89\x8D")) + "</div>";
                rml += "<div class=\"cfg-chip-btn" + std::string(saved ? " active" : "") + "\" data-act=\"preset:load:" + std::to_string(slot) + "\">" +
                       (saved ? TrStr("preset.load_one", "\xE4\xB8\x80\xE9\x94\xAE\xE8\xAF\xBB\xE5\x8F\x96")
                              : TrStr("preset.unsaved", "\xE6\x9C\xAA\xE4\xBF\x9D\xE5\xAD\x98")) + "</div>";
                rml += "</div></div>";
            }
            if (editingPresetSlot_ >= 1 && editingPresetSlot_ <= 4) {
                rml += "<div class=\"cfg-section-title\" style=\"color: #FFB84A;\">" +
                       TrStr("preset.edit_hint", "\xE7\x9B\xB4\xE6\x8E\xA5\xE9\x94\xAE\xE5\x85\xA5\xE6\x88\x96 Ctrl+V \xE7\xB2\x98\xE8\xB4\xB4\xE4\xB8\xAD\xE6\x96\x87\xEF\xBC\x8C" "Enter \xE7\xA1\xAE\xE8\xAE\xA4") + "</div>";
            } else if (!presetToast_.empty() && GetHudState().elapsedTime < presetToastUntil_) {
                rml += "<div class=\"cfg-section-title\" style=\"color: #5CE89A;\">" + EscapeMenuRml(presetToast_) + "</div>";
            }
            rml += "</div>";

            rml += "<div class=\"cfg-group\"><div class=\"cfg-group-hdr\">" + TrStr("grp.dbg_native", "\xE5\x8E\x9F\xE7\x94\x9F\xE7\x95\x8C\xE9\x9D\xA2\xE9\xA2\x84\xE8\xA7\x88") + "</div>";
            rml += "<div class=\"cfg-debug-grid\">";
            rml += "<div class=\"cfg-dbg-btn\" data-act=\"dbg:pickup\">" + TrStr("dbg.pickup", "\xE6\x8B\xBE\xE5\x8F\x96\xE6\x8F\x90\xE7\xA4\xBA") + "</div>";
            rml += "<div class=\"cfg-dbg-btn\" data-act=\"dbg:hev\">" + TrStr("dbg.hev", "HEV \xE5\xBC\x82\xE5\xB8\xB8\xE7\x8A\xB6\xE6\x80\x81") + "</div>";
            rml += "<div class=\"cfg-dbg-btn\" data-act=\"dbg:dmg\">" + TrStr("dbg.dmg", "\xE5\x8F\x97\xE5\x87\xBB\xE7\xA2\x8E\xE7\x94\xB2\xE6\xA8\xA1\xE6\x8B\x9F") + "</div>";
            rml += "<div class=\"cfg-dbg-btn\" data-act=\"dbg:hitmark\">" + TrStr("dbg.hitmark", "\xE5\x91\xBD\xE4\xB8\xAD\xE5\x8F\x8D\xE9\xA6\x88") + "</div>";
            rml += "<div class=\"cfg-dbg-btn\" data-act=\"dbg:isac\">" + TrStr("dbg.isac", "\xE5\x9C\xB0\xE5\x9B\xBE\xE5\x89\xA7\xE6\x83\x85\xE6\xA8\xAA\xE5\xB9\x85") + "</div>";
            rml += "<div class=\"cfg-dbg-btn\" data-act=\"dbg:notify\">" + TrStr("dbg.notify", "\xE5\xB7\xA6\xE4\xB8\x8A\xE9\x80\x9A\xE7\x9F\xA5") + "</div>";
            rml += "<div class=\"cfg-dbg-btn\" data-act=\"dbg:center\">" + TrStr("dbg.center", "\xE5\xB1\x85\xE4\xB8\xAD\xE6\x8F\x90\xE7\xA4\xBA") + "</div>";
            rml += "<div class=\"cfg-dbg-btn\" data-act=\"dbg:menu\">" + TrStr("dbg.menu", "\xE4\xBA\xA4\xE4\xBA\x92\xE8\x8F\x9C\xE5\x8D\x95") + "</div>";
            rml += "<div class=\"cfg-dbg-btn\" data-act=\"dbg:vote\">" + TrStr("dbg.vote", "\xE6\x8A\x95\xE7\xA5\xA8\xE5\xBC\xB9\xE7\xAA\x97") + "</div>";
            rml += "<div class=\"cfg-dbg-btn\" data-act=\"dbg:chat\">" + TrStr("dbg.chat", "\xE8\x81\x8A\xE5\xA4\xA9\xE6\xB6\x88\xE6\x81\xAF") + "</div>";
            rml += "<div class=\"cfg-dbg-btn\" data-act=\"dbg:scoreboard\">" + TrStr("dbg.scoreboard", "\xE8\xAE\xA1\xE5\x88\x86\xE6\x9D\xBF\xE9\xA2\x84\xE8\xA7\x88 (Tab)") + "</div>";
            rml += "<div class=\"cfg-dbg-btn\" data-act=\"dbg:grenade\">" + TrStr("dbg.grenade", "\xE6\x89\x8B\xE9\x9B\xB7\xE9\xA2\x84\xE8\xAD\xA6\xE6\xA8\xA1\xE6\x8B\x9F") + "</div>";
            rml += "<div class=\"cfg-dbg-btn\" data-act=\"dbg:vfx\">" + TrStr("dbg.vfx", "3D \xE5\x85\x89\xE7\x8E\xAF/\xE6\x8E\x89\xE8\x90\xBD\xE5\x85\x89\xE6\x9F\xB1") + "</div>";
            rml += "</div></div>";

            // Full-width utility buttons (.cfg-wide-btn) so long labels never overlap!
            rml += "<div class=\"cfg-group\"><div class=\"cfg-group-hdr\">" + TrStr("grp.dev_tools", "\xE5\xBC\x80\xE5\x8F\x91\xE5\xB7\xA5\xE5\x85\xB7\xE4\xB8\x8E\xE9\x87\x8D\xE7\xBD\xAE") + "</div>";
            rml += "<div class=\"cfg-wide-btn\" data-act=\"dbg:reset_layout\">" + TrStr("dbg.reset_layout", "\xE5\xBA\x94\xE7\x94\xA8\xE6\x8E\xA8\xE8\x8D\x90\xE9\x98\xB2\xE9\x87\x8D\xE5\x8F\xA0\xE5\xB8\x83\xE5\xB1\x80 (\xE4\xBB\x85\xE9\x87\x8D\xE7\xBD\xAE\xE4\xBD\x8D\xE7\xBD\xAE)") + "</div>";
            rml += "<div class=\"cfg-wide-btn\" data-act=\"dbg:reload\">" + TrStr("dbg.reload", "\xE7\x83\xAD\xE9\x87\x8D\xE8\xBD\xBD\xE7\x95\x8C\xE9\x9D\xA2\xE4\xB8\x8E\xE8\xAF\xAD\xE8\xA8\x80\xE5\x8C\x85 (RML / RCSS / Lang)") + "</div>";
            rml += MakeToggleRow("sdiv_dump_hudtext", Tr("lbl.dump_hudtext", "\xE6\xB6\x88\xE6\x81\xAF\xE6\x8A\x93\xE5\x8C\x85\xE6\x97\xA5\xE5\xBF\x97"), IsDumpHudTextEnabled());
            rml += MakeToggleRow("sdiv_debug", Tr("lbl.debug_log", "\xE8\xAF\xA6\xE7\xBB\x86\xE8\xB0\x83\xE8\xAF\x95\xE6\x97\xA5\xE5\xBF\x97"), IsDebugEnabled());
            {
                const double now = GetHudState().elapsedTime;
                const bool confirming = (resetConfirmUntil_ > now);
                if (confirming) {
                    int secLeft = static_cast<int>(std::ceil(resetConfirmUntil_ - now));
                    rml += "<div class=\"cfg-danger-btn confirm\" data-act=\"reset_all\">" +
                           TrStr("btn.reset_confirm", "\xE5\x86\x8D\xE6\xAC\xA1\xE7\x82\xB9\xE5\x87\xBB\xE7\xA1\xAE\xE8\xAE\xA4\xE6\x81\xA2\xE5\xA4\x8D\xE5\x85\xA8\xE9\x83\xA8\xE9\xBB\x98\xE8\xAE\xA4") +
                           " (" + std::to_string((std::max)(1, secLeft)) + "s)</div>";
                } else {
                    rml += "<div class=\"cfg-danger-btn\" data-act=\"reset_all\">" + TrStr("btn.reset_all", "\xE6\x81\xA2\xE5\xA4\x8D\xE5\x85\xA8\xE9\x83\xA8\xE9\xBB\x98\xE8\xAE\xA4\xE8\xAE\xBE\xE7\xBD\xAE") + "</div>";
                }
            }
            rml += "</div>";
        } else {
            // Tab 3 (Last tab): Open Server Bridge
            const auto& bridge = ServerBridge::Instance();
            const bool bridgeConnected = bridge.IsConnected();

            // Card 1 (Top): Server Bridge Protocol Status + Master Toggle
            rml += "<div class=\"cfg-group\"><div class=\"cfg-group-hdr\">" +
                   TrStr("grp.bridge_proto_only", "\xE6\x9C\x8D\xE5\x8A\xA1\xE7\xAB\xAF\xE6\xA1\xA5\xE6\x8E\xA5\xE5\x8D\x8F\xE8\xAE\xAE") + "</div>";
            if (bridgeConnected) {
                std::string onlineText = TrStr("bridge.status.online", "\xE5\xB7\xB2\xE8\xBF\x9E\xE6\x8E\xA5\xE6\x9C\x8D\xE5\x8A\xA1\xE7\xAB\xAF\xE6\xA1\xA5\xE6\x8E\xA5");
                if (!bridge.GetServerName().empty()) {
                    onlineText += " \xC2\xB7 " + bridge.GetServerName();
                }
                rml += "<div class=\"np-status-banner online\"><span class=\"np-dot\"></span><span class=\"np-text\">" + onlineText + "</span></div>";
            } else {
                rml += "<div class=\"np-status-banner offline\"><span class=\"np-dot\"></span><span class=\"np-text\">" +
                       TrStr("bridge.status.offline", "\xE6\x9C\xAA\xE6\xA3\x80\xE6\xB5\x8B\xE5\x88\xB0\xE6\xA1\xA5\xE6\x8E\xA5\xE6\x9C\x8D\xE5\x8A\xA1\xE7\xAB\xAF (\xE6\x94\xAF\xE6\x8C\x81\xE4\xBB\xBB\xE6\x84\x8F\xE6\x8E\xA5\xE5\x85\xA5 SDIV \xE5\x8D\x8F\xE8\xAE\xAE\xE7\x9A\x84\xE6\x9C\x8D)") +
                       "</span></div>";
            }
            rml += MakeToggleRow("sdiv_bridge", Tr("lbl.bridge_en", "\xE5\x90\xAF\xE7\x94\xA8\xE6\x9C\x8D\xE5\x8A\xA1\xE7\xAB\xAF\xE6\xA1\xA5\xE6\x8E\xA5\xE5\x8D\x8F\xE8\xAE\xAE"), IsBridgeEnabled());
            rml += "</div>";

            const std::string unavailOffline = TrStr(
                "bridge.unavail.offline",
                "\xE4\xB8\x8D\xE5\x8F\xAF\xE7\x94\xA8 \xC2\xB7 \xE5\xBD\x93\xE5\x89\x8D\xE6\x9C\xAA\xE8\xBF\x9E\xE6\x8E\xA5\xE6\xA1\xA5\xE6\x8E\xA5\xE6\x9C\x8D\xE5\x8A\xA1\xE7\xAB\xAF (\xE9\x9C\x80\xE6\x9C\x8D\xE5\x8A\xA1\xE7\xAB\xAF\xE6\x8E\xA5\xE5\x85\xA5 SDIV \xE5\x8D\x8F\xE8\xAE\xAE)");
            const std::string unavailNoCap = TrStr(
                "bridge.unavail.unsupported",
                "\xE4\xB8\x8D\xE5\x8F\xAF\xE7\x94\xA8 \xC2\xB7 \xE5\xBD\x93\xE5\x89\x8D\xE6\x9C\x8D\xE5\x8A\xA1\xE5\x99\xA8\xE6\x9C\xAA\xE5\x90\xAF\xE7\x94\xA8\xE6\xAD\xA4\xE8\x83\xBD\xE5\x8A\x9B");

            // Card 2: Built-in 3D Monster Overhead HP Bars (capability-gated: mobhp)
            rml += "<div class=\"cfg-group\"><div class=\"cfg-group-hdr\">" +
                   TrStr("grp.bridge_mobhp", "\xE6\x80\xAA\xE7\x89\xA9\xE5\xA4\xB4\xE9\xA1\xB6 3D \xE8\xA1\x80\xE6\x9D\xA1") + "</div>";
            if (!bridgeConnected) {
                rml += "<div class=\"cfg-unavail-note\">" + unavailOffline + "</div>";
            } else if (!bridge.HasCap(BridgeCap_MobHp)) {
                rml += "<div class=\"cfg-unavail-note\">" + unavailNoCap + "</div>";
            } else {
                rml += MakeToggleRow("sdiv_world_mob_hp", Tr("lbl.world_mob_hp", "\xE6\x80\xAA\xE7\x89\xA9\xE5\xA4\xB4\xE9\xA1\xB6 3D \xE8\xA1\x80\xE6\x9D\xA1"), IsWorldMobHpEnabled());
                rml += MakeToggleRow("sdiv_world_mob_name", Tr("lbl.world_mob_name", "\xE6\x80\xAA\xE7\x89\xA9\xE8\xA1\x80\xE6\x9D\xA1\xE6\x98\xBE\xE7\xA4\xBA\xE5\x90\x8D\xE7\xA7\xB0"), IsWorldMobNameEnabled());
                rml += MakeSliderRow("sdiv_world_mob_height", Tr("lbl.world_mob_height", "\xE6\x80\xAA\xE7\x89\xA9\xE8\xA1\x80\xE6\x9D\xA1\xE9\xAB\x98\xE5\xBA\xA6\xE5\x81\x8F\xE7\xA7\xBB"), GetWorldMobHeightPx(), -10.0f, 40.0f, 2.0f, "%.0f px");
            }
            rml += "</div>";

            // Card 3: Built-in 3D Floating Damage Numbers (capability-gated: dmg)
            rml += "<div class=\"cfg-group\"><div class=\"cfg-group-hdr\">" +
                   TrStr("grp.bridge_dmg", "3D \xE4\xBC\xA4\xE5\xAE\xB3\xE9\xA3\x98\xE5\xAD\x97") + "</div>";
            if (!bridgeConnected) {
                rml += "<div class=\"cfg-unavail-note\">" + unavailOffline + "</div>";
            } else if (!bridge.HasCap(BridgeCap_Dmg)) {
                rml += "<div class=\"cfg-unavail-note\">" + unavailNoCap + "</div>";
            } else {
                rml += MakeToggleRow("sdiv_world_dmg_num", Tr("lbl.world_dmg_num", "3D \xE4\xBC\xA4\xE5\xAE\xB3\xE9\xA3\x98\xE5\xAD\x97"), IsWorldDmgNumEnabled());
                int dmStyle = GetDmgNumMotion();
                rml += "<div class=\"cfg-section-title\">" + TrStr("lbl.dmg_motion", "\xE9\xA3\x98\xE5\xAD\x97\xE8\xBF\x90\xE5\x8A\xA8\xE8\xBD\xA8\xE8\xBF\xB9") + "</div><div class=\"cfg-btn-row\">";
                const char* dmLabels[4] = {
                    Tr("dmg.m0", "\xE4\xBE\xA7\xE7\x94\xA9\xE5\xBC\xA7"),
                    Tr("dmg.m1", "\xE5\x9E\x82\xE7\x9B\xB4\xE4\xB8\x8A\xE6\xB5\xAE"),
                    Tr("dmg.m2", "\xE6\x8A\x9B\xE7\x89\xA9\xE5\xBC\xB9\xE8\xB7\xB3"),
                    Tr("dmg.m3", "\xE7\x88\x86\xE5\x8F\x91\xE5\xAE\x9A\xE6\xA0\xBC")
                };
                for (int i = 0; i < 4; ++i) {
                    rml += (dmStyle == i) ? "<div class=\"cfg-chip-btn active\" data-act=\"set:sdiv_dmg_motion:" : "<div class=\"cfg-chip-btn\" data-act=\"set:sdiv_dmg_motion:";
                    rml += std::to_string(i) + "\">" + std::string(dmLabels[i]) + "</div>";
                }
                rml += "</div>";
                rml += MakeSliderRow("sdiv_dmg_scale", Tr("lbl.dmg_scale", "\xE9\xA3\x98\xE5\xAD\x97\xE5\xA4\xA7\xE5\xB0\x8F"), GetDmgNumScale(), 0.45f, 1.50f, 0.05f, "%.2fx");
                rml += MakeSliderRow("sdiv_dmg_crit_scale", Tr("lbl.dmg_crit_scale", "\xE6\x9A\xB4\xE5\x87\xBB\xE4\xB8\x8E\xE5\x87\xBB\xE6\x9D\x80\xE5\x80\x8D\xE7\x8E\x87"), GetDmgCritScale(), 1.00f, 2.00f, 0.05f, "%.2fx");
            }
            rml += "</div>";

            // Dynamic Open Bridge v2 Server-Registered Building-Block Widgets (auto-discovered!)
            if (!bridge.GetWidgets().empty()) {
                for (const auto& bw : bridge.GetWidgets()) {
                    const bool wEn = bridge.IsWidgetEnabled(bw.id);
                    const float wSc = bridge.GetWidgetScale(bw.id);
                    rml += "<div class=\"cfg-group\"><div class=\"cfg-group-hdr\">" +
                           TrStr("grp.bridge_widget_prefix", "\xE6\x9C\x8D\xE5\x8A\xA1\xE5\x99\xA8\xE8\x87\xAA\xE5\xAE\x9A\xE4\xB9\x89\xE9\x9D\xA2\xE6\x9D\xBF \xC2\xB7 ") +
                           bw.title + "</div>";
                    rml += "<div class=\"cfg-row\" data-act=\"wgttog:" + bw.id + "\">"
                           "<span class=\"cfg-label\">" + TrStr("lbl.wgt_en", "\xE6\x98\xBE\xE7\xA4\xBA\xE6\xAD\xA4\xE9\x9D\xA2\xE6\x9D\xBF") + "</span>"
                           "<span class=\"cfg-pill ";
                    rml += wEn ? "on\">ON" : "off\">OFF";
                    rml += "</span></div>";

                    std::string scKey = "wgt_sc_" + bw.id;
                    rml += MakeSliderRow(scKey.c_str(), Tr("lbl.wgt_scale", "\xE9\x9D\xA2\xE6\x9D\xBF\xE7\xBC\xA9\xE6\x94\xBE"), wSc, 0.55f, 1.80f, 0.05f, "%.2fx");

                    for (const auto& opt : bw.options) {
                        const bool optOn = bridge.GetWidgetOpt(bw.id, opt.key, opt.defaultVal);
                        rml += "<div class=\"cfg-row\" data-act=\"wgtopt:" + bw.id + ":" + opt.key + "\">"
                               "<span class=\"cfg-label\">" + opt.label + "</span>"
                               "<span class=\"cfg-pill ";
                        rml += optOn ? "on\">ON" : "off\">OFF";
                        rml += "</span></div>";
                    }
                    rml += "<div class=\"cfg-dbg-btn cfg-wide-btn\" data-act=\"wgtrst:" + bw.id + "\">" +
                           TrStr("lbl.wgt_reset", "\xE9\x87\x8D\xE7\xBD\xAE\xE6\xAD\xA4\xE9\x9D\xA2\xE6\x9D\xBF\xE4\xBD\x8D\xE7\xBD\xAE\xE4\xB8\x8E\xE7\xBC\xA9\xE6\x94\xBE") +
                           "</div></div>";
                }
            }
        }

        if (rml != lastScrollRml_) {
            const bool tabChanged = (activeTab_ != lastRenderedTab_);
            if (tabChanged && lastRenderedTab_ >= 0) {
                tabAnim_ = 0.0f;
            }
            const float savedScroll = tabChanged ? 0.0f : scrollEl->GetScrollTop();
            scrollEl->SetInnerRML(rml);
            scrollEl->SetScrollTop(savedScroll);
            pendingScrollTop_ = savedScroll;
            hasPendingScrollRestore_ = true;
            lastScrollRml_ = std::move(rml);
            lastRenderedTab_ = activeTab_;
        }
    }
}

} // namespace sdiv
