#pragma once

#include "data/hud_state.h"
#include "render/gl_api.h"

namespace sdiv {

// Modern OpenGL 3.3 Core SDF renderer for crisp resolution-independent center-screen Division 2 elements:
//   - Bottom-right magazine gauge arc + 360-degree clockwise reload progress ring
//   - Animated directional damage arcs (world-tracked with impact snap-in & taper)
//   - Optional toggleable Division 2 dynamic tactical crosshair (sdiv_crosshair 1)
class TacticalOverlay {
public:
    TacticalOverlay() = default;
    ~TacticalOverlay();

    bool Initialize();
    void Shutdown();
    void Render(int viewportWidth, int viewportHeight, const HudState& state);

private:
    bool CreateProgram();

    gl::Api gl_{};
    bool ready_ = false;
    GLuint program_ = 0;
    GLuint vao_ = 0;

    // Uniform locations
    GLint locViewport_ = -1;
    GLint locDpScale_ = -1;
    GLint locTime_ = -1;

    GLint locShowAmmoArc_ = -1;
    GLint locClipRatio_ = -1;
    GLint locLowAmmo_ = -1;
    GLint locEmptyAmmo_ = -1;
    GLint locIsReloading_ = -1;
    GLint locReloadProgress_ = -1;
    GLint locReloadFlash_ = -1;
    GLint locFireKick_ = -1;
    GLint locArcPos_ = -1;
    GLint locArcRadius_ = -1;
    GLint locArcThick_ = -1;
    GLint locArcColor_ = -1;

    GLint locShowCrosshair_ = -1;
    GLint locCrosshairStyle_ = -1;
    GLint locCrosshairGap_ = -1;
    GLint locCrosshairSize_ = -1;
    GLint locCrosshairThick_ = -1;
    GLint locCrosshairDot_ = -1;
    GLint locCrosshairOutline_ = -1;
    GLint locCrosshairColor_ = -1;

    GLint locHmAlpha_ = -1;
    GLint locHmSpread_ = -1;
    GLint locHmStyle_ = -1;
    GLint locHmKill_ = -1;
    GLint locHmColor_ = -1;

    GLint locDmgCount_ = -1;
    GLint locDmgHits_ = -1;
    GLint locDmgFlash_ = -1;

    GLint locPulseProgress_ = -1;
    GLint locPulseColor_ = -1;
    GLint locVignetteAlpha_ = -1;
    GLint locVignetteColor_ = -1;

    float smoothSpread_ = 0.0f;
};

} // namespace sdiv
