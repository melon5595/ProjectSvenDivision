#include "core/vanilla_hud.h"
#include "core/cvars.h"
#include "core/plugin.h"
#include "data/usermsg_hook.h"

#include <cstdint>

namespace sdiv {

namespace {

// Sven Co-op CHudBase layout (svencoop_sdk/cl_dll/hud.h):
//   +0x00 vptr (4B)
//   +0x04 POSITION m_pos { int x, y } (8B)
//   +0x0C int m_type (4B)
//   +0x10 int m_iFlags (4B, bit 0 == HUD_ACTIVE)
constexpr size_t kHudBaseFlagsOffset = 0x10;
constexpr unsigned long kHudActiveBit = 1ul;

// Sven Co-op gHUD linked list order:
//   [0] Health, [1] Battery, [2] Ammo, [3] Train (never hide), [4] Flashlight, [5] Crosshair
constexpr int kPanelHealth = 0;
constexpr int kPanelBattery = 1;
constexpr int kPanelAmmo = 2;
constexpr int kPanelFlashlight = 4;
constexpr int kPanelCrosshair = 5;
constexpr int kMaxPanels = 6;

struct HudListNode {
    uintptr_t panel;
    HudListNode* next;
};

uintptr_t g_hudAddr = 0;
uintptr_t g_panels[kMaxPanels] = {};
int g_panelCount = 0;
bool g_resolvedAttempted = false;

bool ResolveGHudAddress() {
    if (g_hudAddr) return true;
    if (!g_pMetaHookAPI) return false;

    PVOID clientBase = g_pMetaHookAPI->GetClientBase();
    if (!clientBase) return false;

    // 1. Official MetaHookSv gamedata symbol lookup (zero hardcoded RVA maintenance)
    if (g_pMetaHookAPI->ResolveGameSymbol) {
        PVOID outAddr = nullptr;
        mh_gamesymbol_status_t st = g_pMetaHookAPI->ResolveGameSymbol(
            clientBase, "gHUD", MH_GAMESYMBOL_KIND_GLOBAL, &outAddr);
        if (st == MH_GAMESYMBOL_OK && outAddr) {
            g_hudAddr = reinterpret_cast<uintptr_t>(outAddr);
            Log("Resolved client gHUD via MetaHookSv gamedata at 0x%08X.\n",
                static_cast<unsigned int>(g_hudAddr));
            return true;
        }
    }

    // 2. Fallback signature scan for gHUD in client.dll (when CaptionMod gamedata is not installed)
    DWORD clientSize = g_pMetaHookAPI->GetClientSize();
    if (clientSize > 0 && g_pMetaHookAPI->SearchPatternMasked) {
        static const BYTE kPat[] = {
            0xE8, 0x00, 0x00, 0x00, 0x00,
            0xB9, 0x00, 0x00, 0x00, 0x00,
            0xE8, 0x00, 0x00, 0x00, 0x00,
            0xE9, 0x00, 0x00, 0x00, 0x00
        };
        static const BYTE kMask[] = {
            1, 0, 0, 0, 0,
            1, 0, 0, 0, 0,
            1, 0, 0, 0, 0,
            1, 0, 0, 0, 0
        };
        PVOID hit = g_pMetaHookAPI->SearchPatternMasked(clientBase, clientSize, kPat, kMask, sizeof(kPat));
        if (hit) {
            const auto* bytes = static_cast<const uint8_t*>(hit);
            uintptr_t candidate = *reinterpret_cast<const uintptr_t*>(bytes + 6);
            uintptr_t baseAddr = reinterpret_cast<uintptr_t>(clientBase);
            if (candidate >= baseAddr && candidate < baseAddr + clientSize) {
                g_hudAddr = candidate;
                Log("Resolved client gHUD via fallback pattern at 0x%08X.\n",
                    static_cast<unsigned int>(g_hudAddr));
                return true;
            }
        }
    }

    Log("Could not resolve client gHUD; vanilla HUD suppression disabled.\n");
    return false;
}

void RebuildPanelList() {
    g_panelCount = 0;
    if (!g_hudAddr) return;

    auto* node = *reinterpret_cast<HudListNode**>(g_hudAddr);
    while (node && g_panelCount < kMaxPanels) {
        g_panels[g_panelCount++] = node->panel;
        node = node->next;
    }
}

bool ShouldHidePanel(int index) {
    if (!IsPluginEnabled()) return false;

    if (GetHudState().intermission && IsScoreboardEnabled()) {
        return index == kPanelHealth || index == kPanelBattery || index == kPanelAmmo ||
               index == kPanelFlashlight || index == kPanelCrosshair;
    }

    if (index == kPanelCrosshair) {
        return IsDivisionCrosshairEnabled();
    }

    if (!IsHideVanillaEnabled() || !IsVitalsEnabled()) {
        return false;
    }

    switch (index) {
        case kPanelHealth:
        case kPanelBattery:
        case kPanelFlashlight:
            return true;
        case kPanelAmmo: {
            // If Division 2 Weapon Selector is active, always suppress vanilla CHudAmmo buckets;
            // otherwise temporarily show vanilla CHudAmmo while navigating the native weapon selector.
            if (IsWeaponSelectorEnabled()) {
                return true;
            }
            const auto& state = GetHudState();
            return state.elapsedTime >= state.weaponSelectUntil;
        }
        default:
            return false;
    }
}

} // namespace

void InitVanillaHudSuppressor() {
    g_resolvedAttempted = true;
    if (ResolveGHudAddress()) {
        RebuildPanelList();
    }
}

void ShutdownVanillaHudSuppressor() {
    g_hudAddr = 0;
    g_panelCount = 0;
    g_resolvedAttempted = false;
}

VanillaHudSuppressScope::VanillaHudSuppressScope() {
    if (!g_resolvedAttempted) {
        InitVanillaHudSuppressor();
    }
    if (!g_hudAddr) return;
    if (g_panelCount == 0) {
        RebuildPanelList();
    }

    for (int i = 0; i < g_panelCount && i < kMaxPanels; ++i) {
        if (!g_panels[i] || !ShouldHidePanel(i)) continue;
        auto* flags = reinterpret_cast<unsigned long*>(g_panels[i] + kHudBaseFlagsOffset);
        if ((*flags & kHudActiveBit) != 0) {
            hiddenFlags_[hiddenCount_++] = flags;
            *flags &= ~kHudActiveBit;
        }
    }
}

VanillaHudSuppressScope::~VanillaHudSuppressScope() {
    for (int i = 0; i < hiddenCount_; ++i) {
        *hiddenFlags_[i] |= kHudActiveBit;
    }
}

} // namespace sdiv
