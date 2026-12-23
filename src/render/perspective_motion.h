#pragma once

#include "data/hud_state.h"

namespace sdiv {

struct MotionPose {
    float offsetX = 0.0f;
    float offsetY = 0.0f;
    float rotYDeg = 0.0f;
    float rotXDeg = 0.0f;
};

class PerspectiveMotion {
public:
    void Reset();
    MotionPose Update(const HudState& state, float tiltScale, float swayScale, float baseRotYSign, float glitchScale = 1.0f);

private:
    float posX_ = 0.0f;
    float posY_ = 0.0f;
    float velX_ = 0.0f;
    float velY_ = 0.0f;

    float rotY_ = 0.0f;
    float rotX_ = 0.0f;
    float rotVelY_ = 0.0f;
    float rotVelX_ = 0.0f;
    float curBaseRotY_ = 6.5f;

    // Division 2 locomotion & impact physics state (stride bob, jump/land thump, damage kick)
    float bobPhase_ = 0.0f;
    float prevVelUp_ = 0.0f;
    bool wasAirborne_ = false;
    double lastTriggeredHitAt_ = -100.0;
};

} // namespace sdiv
