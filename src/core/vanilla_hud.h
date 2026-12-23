#pragma once

namespace sdiv {

void InitVanillaHudSuppressor();
void ShutdownVanillaHudSuppressor();

// RAII scope that hides native Health / Battery / Ammo / Flashlight (and Crosshair when Division crosshair is active)
// strictly for the duration of g_exportfuncs.HUD_Redraw, then immediately restores all HUD_ACTIVE flags.
class VanillaHudSuppressScope {
public:
    VanillaHudSuppressScope();
    ~VanillaHudSuppressScope();

    VanillaHudSuppressScope(const VanillaHudSuppressScope&) = delete;
    VanillaHudSuppressScope& operator=(const VanillaHudSuppressScope&) = delete;

private:
    unsigned long* hiddenFlags_[6] = {};
    int hiddenCount_ = 0;
};

} // namespace sdiv
