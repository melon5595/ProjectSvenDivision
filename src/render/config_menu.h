#pragma once

#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/EventListener.h>

#include <memory>
#include <string>
#include <vector>

namespace sdiv {

// In-game Division 2 GUI HUD Customizer & Free-Drag Layout Editor (Insert / sdiv_menu)
class ConfigMenu {
public:
    static ConfigMenu& Instance();

    void AttachDocument(Rml::Context* ctx, Rml::ElementDocument* doc);
    void DetachDocument();

    bool IsOpen() const { return isOpen_; }
    bool IsDragMode() const { return isOpen_ && dragMode_; }

    void Open();
    void Close();
    void Toggle();

    // Called from HUD_Key_Event. Returns true if the menu consumed the key.
    bool HandleKeyEvent(int down, int keynum);
    // Called from IN_MouseEvent while menu is open (handles builds that route clicks via IN_MouseEvent).
    void HandleMouseState(int mstate);

    // Called every frame from UiHost::RenderFrame (also finishes smooth slide-out after Close()).
    void UpdateAndSync(int viewportWidth, int viewportHeight, int uiWidth, int uiHeight);
    // Called right after context_->Update() so preserved scroll position sticks after layout pass.
    void PostContextUpdate();

private:
    ConfigMenu() = default;

    struct DragTarget {
        std::string id;
        std::string label;
        const char* cvarX = nullptr;
        const char* cvarY = nullptr;
        const char* cvarScale = nullptr;
        float curScale = 1.0f;
        float xPx = 0.0f;
        float yPx = 0.0f;
        float wPx = 100.0f;
        float hPx = 60.0f;
        // Anchor mode: 0=left-top, 1=center-top, 2=right-top, 3=right-bottom, 4=left-bottom
        int anchorMode = 0;
        bool isBridge = false;
        std::string widgetId; // Non-empty for dynamic Open Bridge v2 server widgets
    };

    struct ActiveSliderDrag {
        bool active = false;
        std::string cvarName;
        std::string fmt;
        float minV = 0.0f;
        float maxV = 1.0f;
        float step = 0.05f;
        float trackLeft = 0.0f;
        float trackWidth = 100.0f;
    };

    class MenuClickListener;
    friend class MenuClickListener;

    void HandleAction(const std::string& act, Rml::Element* target, const Rml::Event& ev, bool isMouseDown);
    void ApplySliderDragAtX(float mx);
    void BuildDragTargets(int viewportWidth, int viewportHeight, float dpi);
    void HandleMouseButton(int button, bool down);
    void HandleMouseWheel(float delta);
    void SyncMenuDom(int viewportWidth, int viewportHeight, float dpi);
    void CycleTacticalSlot(int slotIndex);

    Rml::Context* context_ = nullptr;
    Rml::ElementDocument* doc_ = nullptr;
    std::unique_ptr<MenuClickListener> clickListener_;

    bool isOpen_ = false;
    bool dragMode_ = false;
    bool showBridgeDrag_ = false; // Auto-enabled when connected to a bridge server; 1-click toggleable offline
    bool drawerCollapsed_ = false;
    int activeTab_ = 0; // 0 = Toggles, 1 = Layout & Visuals, 2 = Debug Preview
    int lastRenderedTab_ = -1;
    int wasSdlRelative_ = 0;
    bool mouseBtnDown_[2] = {false, false};
    float drawerAnim_ = 0.0f; // 0 = hidden off-left, 1 = fully slid in
    float toolbarAnim_ = 0.0f; // 0 = hidden off-top, 1 = slid down
    float tabAnim_ = 1.0f;     // 0 -> 1 smooth fade + rise on tab switch

    int mouseX_ = 640;
    int mouseY_ = 360;
    int lastUiW_ = 1920;
    int lastUiH_ = 1080;
    float lastUiDpi_ = 1.5f;

    std::vector<DragTarget> dragTargets_;
    std::string draggingId_;
    float dragGrabOffX_ = 0.0f;
    float dragGrabOffY_ = 0.0f;
    float snapGuideX_ = -1.0f; // >=0 when magnetically snapped horizontally (screen px)
    float snapGuideY_ = -1.0f; // >=0 when magnetically snapped vertically (screen px)
    std::string presetToast_;
    double presetToastUntil_ = -100.0;
    int editingPresetSlot_ = 0; // 1..4 when renaming a custom preset slot inline
    std::string editingPresetBuf_;

    ActiveSliderDrag sliderDrag_{};
    double resetConfirmUntil_ = -100.0;
    bool hasPendingScrollRestore_ = false;
    float pendingScrollTop_ = 0.0f;

    std::string lastTopRml_;
    std::string lastScrollRml_;
    std::string lastDragRml_;

    // Dirty-state caches to prevent 144Hz full RmlUi drawer layout invalidation while Home is open
    float lastAppliedDrawerAnim_ = -1.0f;
    float lastAppliedToolbarAnim_ = -1.0f;
    float lastAppliedTabAnim_ = -1.0f;
    int lastCursorX_ = -9999;
    int lastCursorY_ = -9999;
    int lastCursorVis_ = -1;
    int lastDragOvOp_ = -1;
    std::string lastDtbLabel_;
    std::string lastDtbBridge_;
    std::string lastDtbExpand_;
    std::string lastDtbExit_;
    std::string lastDrawerHint_;
    bool menuDirty_ = true;
    double lastMenuSyncAt_ = -100.0;
};

} // namespace sdiv
