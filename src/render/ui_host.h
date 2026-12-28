#pragma once

#include "render/minimap_renderer.h"
#include "render/perspective_motion.h"
#include "render/rml_render_interface.h"
#include "render/rml_system_interface.h"
#include "render/tactical_overlay.h"
#include "render/world_hud_renderer.h"

#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/DataModelHandle.h>
#include <RmlUi/Core/ElementDocument.h>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

class IMetaRenderer;
class IGameUI;
namespace vgui {
class IInput;
class IPanel;
}

namespace sdiv {

struct TacSlotVm {
    std::string tag;
    std::string value;
    std::string accent; // "", "green", "blue", "orange", "alert"
};

class UiHost {
public:
    static UiHost& Instance();

    void Initialize();
    void Shutdown();
    void OnVidInit();
    void OnMapChange();
    void RequestReload();

    // Called by MetaHookSv Renderer.dll OnRenderEndFrame callback (used when Home customizer is open)
    void RenderFromMetaRenderer();
    // Called by HUD_Redraw (renders in-game HUD BEFORE native say:, VGUI2 ChatInput, Chinese IME popup & Scoreboard!)
    void RenderInHudRedraw();

    // Hold-Alt mouse interaction for active CTextMenu / Vote / Chat tabs
    bool IsTextMenuMouseActive() const { return tmenuMouseActive_; }
    bool HandleTextMenuMouseClick(bool down);
    void HandleTextMenuMouseState(int mstate);
    void HandleScoreboardMouseClick(bool rightButton, bool down);
    void HandleScoreboardMouseState(int mstate);
    void CloseScoreboardContext();
    bool HasMetaRenderer() const { return usingMetaRenderer_; }

    // Division 2 Chatbox native input alignment (HUD_ChatInputPosition) & history peek
    void OnChatInputPositionQueried(int* x, int* y);
    void TriggerChatHistoryPeek(double now);
    void AfterCapChatThink(void* clientPtr);
    bool BeforeCapChatPaintTraverse(void* clientPtr);
    bool IsChatInputOpen();
    bool HandleChatWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

private:
    UiHost() = default;

    bool TryBindMetaRenderer();
    void UnbindMetaRenderer();
    bool IsHudVisibleNow();
    bool EnsureRmlInitialized();
    void LoadFonts();
    bool SetupDataModel();
    void LoadDocuments();
    void UnloadDocuments();
    void UpdateArmorBarDom(int armor, float trailingArmor, int baseArmor);
    void UpdateHevHazardsDom();
    void UpdateEccoBadgesDom();
    void UpdateVitalsCreditsDom(bool hiddenByTacSlot);
    void UpdateAmmoIconsDom();
    void UpdateOverlayDom();
    void EnsureWselCardPool(size_t needed);
    void UpdateWpnSelectorDoc(bool canShow, bool& docShownThisFrame);
    void UpdateTextMenuMouse(int uiWidth, int uiHeight);
    void UpdateChatDirectMouse(int uiWidth, int uiHeight);
    void ClearChatSelection();
    void CloseChatContextMenu();
    bool HasChatSelection() const;
    std::string ExtractSelectedChatText() const;
    bool HitTestChatLog(float mx, float my, uint64_t& outEntryId, int& outCp, int& outVisIdx) const;
    void SelectChatWordAt(int visIdx, int cp);
    void SelectChatLineAt(int visIdx);
    void NotifyChatCopied(const std::string& label);
    void UpdateScoreboardDom();
    void UpdateScoreboardMouse(int uiWidth, int uiHeight);
    void ReleaseScoreboardMouse();
    void SyncCaptionModChatPanel(int viewportWidth, int viewportHeight);
    void SnapshotCaptionModChatBounds();
    void RestoreCaptionModChatPanel();
    void ReleaseTextMenuMouse();
    void EnsureChatWheelHook(HWND hwnd);
    void UnhookChatWheel();
    void UpdateSquadDom();
    void PopulateCustomSlot(TacSlotVm& out, const std::string& key, int hp, int baseHp, int ap, int baseAp);
    void SetPropCached(Rml::Element* el, const char* key, const char* prop, const std::string& val);
    void RemovePropCached(Rml::Element* el, const char* key, const char* prop);
    GLuint CaptureBlurredBackdrop();
    void RenderFrame(int width, int height, GLuint backdropBlurTex);
    void SyncModelAndMotion();

    class RendererCallbacks;
    std::unique_ptr<RendererCallbacks> rendererCallbacks_;
    IMetaRenderer* metaRenderer_ = nullptr;
    IGameUI* gameUI_ = nullptr;
    vgui::IInput* vguiInput_ = nullptr;
    vgui::IPanel* vguiPanel_ = nullptr;
    bool usingMetaRenderer_ = false;

    std::unique_ptr<RmlSystemInterface> systemInterface_;
    std::unique_ptr<RmlFileInterface> fileInterface_;
    std::unique_ptr<RmlRenderInterface> renderInterface_;
    std::unique_ptr<TacticalOverlay> tacticalOverlay_;
    std::unique_ptr<WorldHudRenderer> worldHudRenderer_;
    std::vector<std::unique_ptr<std::vector<Rml::byte>>> ownedFontBuffers_;

    Rml::Context* context_ = nullptr;
    Rml::ElementDocument* vitalsDoc_ = nullptr;
    Rml::ElementDocument* overlayDoc_ = nullptr;
    Rml::ElementDocument* wpnselDoc_ = nullptr;
    Rml::ElementDocument* menuDoc_ = nullptr;

    struct WselSlotTabDom {
        Rml::Element* tab = nullptr;
        Rml::Element* badge = nullptr;
        Rml::ElementText* badgeTxt = nullptr;
        int lastState = -1; // 0=empty, 1=has, 2=active
        int lastCount = -1;
    };

    struct WselCardDom {
        Rml::Element* card = nullptr;
        Rml::Element* eqBar = nullptr;
        Rml::Element* selFlash = nullptr;
        Rml::Element* iconImg = nullptr;
        Rml::Element* fallbackEl = nullptr;
        Rml::ElementText* fallbackTxt = nullptr;
        Rml::ElementText* nameTxt = nullptr;
        Rml::Element* idxEl = nullptr;
        Rml::ElementText* idxTxt = nullptr;
        Rml::Element* clipEl = nullptr;
        Rml::ElementText* clipTxt = nullptr;
        Rml::Element* resEl = nullptr;
        Rml::ElementText* resTxt = nullptr;
        Rml::Element* altEl = nullptr;
        Rml::ElementText* altTxt = nullptr;
        bool visible = false;
        bool equipped = false;
        bool emptyAmmo = false;
        bool selected = false;
        bool hasIcon = false;
        std::string imgSrc;
        std::string imgW;
        std::string imgH;
        std::string fallbackStr;
        std::string nameStr;
        std::string idxStr;
        std::string clipStr;
        std::string resStr;
        std::string altStr;
    };

    Rml::Element* wselRootEl_ = nullptr;
    Rml::Element* wselGridEl_ = nullptr;
    Rml::Element* wselFootEl_ = nullptr;
    Rml::ElementText* wselFootPosTxt_ = nullptr;
    Rml::Element* wselFootHintEl_ = nullptr;
    Rml::ElementText* wselFootHintTxt_ = nullptr;
    WselSlotTabDom wselTabs_[10]{};
    std::vector<WselCardDom> wselCards_;
    std::vector<int> wselSlotWeaponIds_;
    uint32_t lastWselGridVer_ = 0;
    uint32_t lastWselSelVer_ = 0;
    int lastWselCols_ = 0;
    int lastWselLang_ = -1;
    int lastWselSlot_ = -1;
    int lastWselTotal_ = 0;
    double wselSelChangedAt_ = -100.0;
    int wselFlashIdx_ = -1;
    std::string lastWselFootHint_;
    Rml::DataModelHandle modelHandle_{};
    std::unique_ptr<MinimapRenderer> minimapRenderer_;

    PerspectiveMotion motion_{};
    bool initialized_ = false;
    bool rmlReady_ = false;
    bool reloadPending_ = false;

    // Smooth 1P <-> 3P anchor interpolation & chatbox dodge / appear animation state
    bool anchorInitialized_ = false;
    float curAnchorX_ = 22.0f;
    float curAnchorY_ = 68.0f;
    float chatDodgeBlend_ = 0.0f;
    float menuDodgeBlend_ = 0.0f;
    float vitalsAppear_ = 0.0f;
    bool wasHudVisible_ = false;
    int prevVitalsWeaponId_ = -1;
    int prevVitalsClip_ = -1;
    int prevVitalsAlt_ = -1;
    int prevVitalsHealth_ = -1;
    int prevVitalsArmor_ = -1;
    double ammoPulseAt_ = -100.0;
    bool ammoPulseIsReload_ = false;
    double altPulseAt_ = -100.0;
    bool altPulseIsReload_ = false;
    double armorBreakFlashAt_ = -100.0;
    double hpFlashAt_ = -100.0;
    int hpFlashDir_ = 0; // -1=damage(red), +1=heal(green)
    double apFlashAt_ = -100.0;
    int apFlashDir_ = 0; // -1=damage(red), +1=gain(blue)
    std::string lastMainMotionTransform_;

    struct SquadAnimSlot {
        bool seen = false;
        int prevHp = 100;
        int prevAp = 0;
        float trailingHp = 100.0f;
        float trailingAp = 0.0f;
        double hitAt = -100.0;
        double apHitAt = -100.0;
        double downAt = -100.0;
        double reviveAt = -100.0;
    };
    SquadAnimSlot squadAnim_[33]{};
    float squadAppear_ = 0.0f;
    bool squadWasShown_ = false;
    double lastSquadDomAt_ = -100.0;
    size_t lastSquadCount_ = 0;

    // Reactive RmlUi DataModel fields (Division 2 frosted cluster)
    float dmHealthPct_ = 100.0f;
    float dmOverHealthPct_ = 0.0f;
    float dmTrailPct_ = 100.0f;
    bool dmWarnHealth_ = false;
    bool dmLowHealth_ = false;
    bool dmHasOverHealth_ = false;
    std::string dmOverHealthText_;

    bool dmHasArmor_ = false;
    bool dmHasOverArmor_ = false;
    std::string dmOverArmorText_;
    int renderedArmorSegCount_ = 0;
    std::vector<int> renderedArmorFills_;
    std::vector<int> renderedArmorTrails_;
    bool lastArmorHitCls_ = false;
    bool lastArmorShatterCls_ = false;
    std::unordered_map<std::string, std::string> propCache_;
    int lastWselHighlightIdx_ = -1;
    std::string lastWselFootPos_;
    bool tmenuMouseActive_ = false;
    int tmenuWasSdlRelative_ = 0;
    bool tmenuMouseDown_ = false;
    int tmenuMouseX_ = 200;
    int tmenuMouseY_ = 360;
    int tmenuHoverSlot_ = 0;
    int voteHoverBtn_ = 0; // 0=none, 1=yes, 2=no
    int chatHoverTab_ = -1;
    int chatHoverBtn_ = 0; // 0=none, 1=min/close, 2=send/say
    bool chatDirectLmbPrev_ = false;
    struct ChatVisSeg {
        int cpStart = 0;
        int cpEnd = 0;
        bool bold = false;
        bool spaceAfter = false;
        float leadingInlineDp = 0.0f;
        float marginRightDp = 0.0f;
    };
    struct ChatVisLine {
        uint64_t entryId = 0;
        bool isPlayer = false;
        std::string fullText;      // Concatenated rendered text of all segments (no CSS-margin spaces)
        std::string copyFullText;  // Readable full line with spaces at segment boundaries
        std::string senderName;
        std::string bodyText;
        std::string extractedLink; // First http(s):// URL or STEAM_0:X:Y token if present
        bool extractedIsSteamId = false;
        std::vector<size_t> cpByteOffsets; // size = totalCodepoints + 1
        std::vector<ChatVisSeg> segments;
    };
    std::vector<ChatVisLine> chatVisLines_;
    int chatLastUiW_ = 1280;
    int chatLastUiH_ = 720;
    bool chatSelecting_ = false;
    uint64_t chatSelAnchorId_ = 0;
    int chatSelAnchorCp_ = 0;
    uint64_t chatSelFocusId_ = 0;
    int chatSelFocusCp_ = 0;
    uint64_t chatLastClickTick_ = 0;
    int chatLastClickX_ = -999;
    int chatLastClickY_ = -999;
    int chatClickStreak_ = 0;
    int chatHoverLineIdx_ = -1;
    uint64_t chatCtxEntryId_ = 0;
    int chatCtxX_ = 0;
    int chatCtxY_ = 0;
    double chatCtxOpenAt_ = -100.0;
    float chatExpandAnim_ = 0.0f;
    std::string chatHoverCtxId_;
    double chatCopyToastUntil_ = -100.0;
    std::string chatCopyToastText_;
    bool sbMouseActive_ = false;
    int sbWasSdlRelative_ = 0;
    bool sbMouseLeftDown_ = false;
    bool sbMouseRightDown_ = false;
    int sbMouseX_ = 640;
    int sbMouseY_ = 360;
    int sbHoverPlayerIdx_ = 0;
    std::string sbHoverCtxId_;
    int sbCtxPlayerIdx_ = 0;
    int sbCtxX_ = 480;
    int sbCtxY_ = 260;
    double sbCtxOpenAt_ = -100.0;
    float sbAnim_ = 0.0f;
    bool sbWasVisible_ = false;
    int sbLastUiW_ = 1280;
    int sbLastUiH_ = 720;
    double lastNpWpnSwitchStamp_ = -100.0;
    struct CapPanelBounds {
        bool valid = false;
        int x = 0;
        int y = 0;
        int w = 0;
        int h = 0;
    };
    unsigned int capChatDialog_ = 0;
    unsigned int capChatHistory_ = 0;
    unsigned int capChatInputLine_ = 0;
    void* capChatClient_ = nullptr;
    void* capChatThinkHook_ = nullptr;
    void* capChatPaintHook_ = nullptr;
    bool capChatTyping_ = false;
    int capTargetX_ = 0;
    int capTargetY_ = 0;
    int capTargetW_ = 360;
    int capTargetH_ = 26;
    int capPromptW_ = 44;
    bool capChatHiddenHistory_ = false;
    CapPanelBounds capOrigDlg_{};
    int capOrigDlgMinW_ = 0;
    int capOrigDlgMinH_ = 0;
    CapPanelBounds capOrigHist_{};
    CapPanelBounds capOrigLine_{};
    CapPanelBounds capOrigPrompt_{};
    CapPanelBounds capOrigInput_{};
    double tmenuReleaseGraceUntil_ = -100.0;
    double lastChatInputQueryAt_ = -100.0;
    double chatInspectUntil_ = -100.0;
    bool hasChatInputAnchor_ = false;
    int chatInputAnchorX_ = 36;
    int chatInputAnchorY_ = 880;
    bool mobNameVisible_[8] = {};
    bool tm3dVisible_[16] = {};
    std::string lastHevHazardsRml_;
    std::string lastEccoRml_;
    std::string lastPickupRml_;
    std::string lastIsacRml_;
    std::string lastRadarRangeRml_;
    std::string lastRadarInfoRml_;
    std::string lastAuxRml_;
    std::string lastWidgetsRml_;
    std::string lastWpnTelRml_;
    std::string lastFiremodeRml_;
    std::string lastSquadRml_;
    std::string lastCreditsRml_;
    std::string lastAmmoIconRml_;
    std::string lastAmmo2IconRml_;
    std::string lastAmmo2ResIconRml_;
    std::string lastCenterRml_;
    std::string lastTextMenuRml_;
    std::string lastVoteRml_;
    std::string lastDownedSpecRml_;
    double localDiedAt_ = -100.0;
    std::string lastLootBadgesRml_;
    std::string lastLootTagRml_;
    std::string lastChatRml_;
    std::string lastChatCtxRml_;
    std::string lastScoreboardRml_;
    std::string lastTargetSideRml_;
    std::string lastTm3dRml_[16];
    std::string lastMobNameRml_[8];
    float smoothFps_ = 60.0f;

    std::string dmWeaponName_ = "READY";
    std::string dmClipText_ = "--";
    std::string dmReserveText_;
    float dmClipPct_ = 100.0f;
    bool dmLowAmmo_ = false;
    bool dmHasAmmoIcon_ = false;

    bool dmHasAltAmmo_ = false;
    std::string dmAltText_ = "--";
    bool dmHasAltReserve_ = false;
    std::string dmAltReserveText_;

    bool dmHasFiremode_ = false;
    int dmFiremodePips_ = 3;
    std::string dmFiremodeLabel_ = "AUTO";
    bool dmFiremodeFlash_ = false;

    bool dmFlashlightOn_ = false;

    // Extensible 2x2 right-side tactical slots (default: HP, AP, FL, SPD)
    TacSlotVm dmSlot0_{};
    TacSlotVm dmSlot1_{};
    TacSlotVm dmSlot2_{};
    TacSlotVm dmSlot3_{};

    std::string dmAnchorLeft_ = "22.0%";
    std::string dmAnchorTop_ = "68.0%";
    std::string dmMotionTransform_ = "none";
};

} // namespace sdiv
