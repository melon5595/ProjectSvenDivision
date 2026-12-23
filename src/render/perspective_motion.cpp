#include "render/perspective_motion.h"

#include <algorithm>
#include <cmath>

namespace sdiv {

namespace {

float Clampf(float v, float lo, float hi) {
    return (std::max)(lo, (std::min)(v, hi));
}

void StepSpring(float& pos, float& vel, float target, float stiffness, float damping, float dt) {
    float accel = (target - pos) * stiffness - vel * damping;
    vel += accel * dt;
    pos += vel * dt;
}

} // namespace

void PerspectiveMotion::Reset() {
    posX_ = posY_ = velX_ = velY_ = 0.0f;
    rotY_ = rotX_ = rotVelY_ = rotVelX_ = 0.0f;
    curBaseRotY_ = 6.5f;
    bobPhase_ = 0.0f;
    prevVelUp_ = 0.0f;
    wasAirborne_ = false;
    lastTriggeredHitAt_ = -100.0;
}

MotionPose PerspectiveMotion::Update(const HudState& state, float tiltScale, float swayScale, float baseRotYSign, float glitchScale) {
    float dt = Clampf(state.deltaTime, 0.001f, 0.05f);
    float s = Clampf(swayScale, 0.0f, 3.0f);
    float t = Clampf(tiltScale, 0.0f, 3.0f);
    float g = Clampf(glitchScale, 0.0f, 2.0f);

    // Smoothly transition base horizontal tilt when toggling 1P (+6.5deg left side) <-> 3P (-6.5deg right side)
    float targetBaseRotY = 6.5f * baseRotYSign * t;
    float blend = Clampf(dt * 10.0f, 0.0f, 1.0f);
    curBaseRotY_ += (targetBaseRotY - curBaseRotY_) * blend;

    // Camera angular velocity & movement/strafe/jump velocity drive holographic inertia
    float yawRate = Clampf(state.deltaYaw / dt, -360.0f, 360.0f);
    float pitchRate = Clampf(state.deltaPitch / dt, -360.0f, 360.0f);

    // 1. Division 2 Locomotion: figure-8 stride bobbing while walking/running on ground
    const bool airborne = std::fabs(state.localVelUp) > 35.0f;
    float bobX = 0.0f;
    float bobY = 0.0f;
    float bobRotX = 0.0f;
    if (!airborne && state.horizontalSpeed > 40.0f && s > 0.01f) {
        float speedNorm = Clampf((state.horizontalSpeed - 40.0f) / 260.0f, 0.0f, 1.35f);
        bobPhase_ += dt * (7.2f + 4.4f * speedNorm);
        if (bobPhase_ > 62.8318f) bobPhase_ -= 62.8318f;
        bobX = std::sin(bobPhase_) * 3.2f * speedNorm * s;
        bobY = (std::fabs(std::cos(bobPhase_)) - 0.5f) * 4.4f * speedNorm * s;
        bobRotX = std::sin(bobPhase_ * 2.0f) * 0.55f * speedNorm * s;
    }

    // 2. Jump upward inertia lag & crisp landing compression thump!
    if (s > 0.01f) {
        if (!wasAirborne_ && state.localVelUp > 130.0f) {
            // Just jumped: HUD dips momentarily under upward acceleration
            velY_ += 78.0f * s;
            rotVelX_ += 9.0f * s;
        } else if (wasAirborne_ && !airborne && prevVelUp_ < -130.0f) {
            // Just landed: tactile downward compression bounce scaled by fall speed
            float impact = Clampf((-prevVelUp_ - 110.0f) / 360.0f, 0.25f, 1.45f);
            velY_ += 145.0f * impact * s;
            rotVelX_ -= 18.0f * impact * s;
        }
    }
    wasAirborne_ = airborne;
    prevVelUp_ = state.localVelUp;

    // 3. Directional damage kick impulse (adds real tactile recoil weight to spring on hit!)
    const double latestHitAt = (std::max)(state.lastHealthHitAt, state.lastArmorHitAt);
    if (g > 0.01f && latestHitAt > lastTriggeredHitAt_ + 0.03 &&
        (state.elapsedTime - latestHitAt) < 0.20) {
        lastTriggeredHitAt_ = latestHitAt;
        const bool isBreak = (state.elapsedTime - state.lastArmorBreakAt) < 0.20;
        float kickAmp = (isBreak ? 1.55f : Clampf(state.lastHitIntensity, 0.45f, 1.15f)) * g;
        velX_ -= 95.0f * kickAmp * baseRotYSign;
        velY_ += 82.0f * kickAmp;
        rotVelY_ -= 26.0f * kickAmp * baseRotYSign;
        rotVelX_ -= 14.0f * kickAmp;
    }

    float targetX = Clampf((yawRate * 0.034f - state.localVelRight * 0.022f) * s + bobX, -18.0f, 18.0f);
    float targetY = Clampf((-pitchRate * 0.028f + state.localVelUp * 0.018f) * s + bobY, -14.0f, 14.0f);
    float targetRotY = Clampf((yawRate * 0.011f - state.localVelRight * 0.0045f) * s, -4.5f, 4.5f);
    float targetRotX = Clampf((pitchRate * 0.008f + state.localVelForward * 0.0032f) * s + bobRotX, -3.5f, 3.5f);

    constexpr float kStiffness = 185.0f;
    constexpr float kDamping = 22.0f;
    StepSpring(posX_, velX_, targetX, kStiffness, kDamping, dt);
    StepSpring(posY_, velY_, targetY, kStiffness, kDamping, dt);
    StepSpring(rotY_, rotVelY_, targetRotY, kStiffness, kDamping, dt);
    StepSpring(rotX_, rotVelX_, targetRotX, kStiffness, kDamping, dt);

    // Division 2 sharp damped impact micro-shake on HP hit / armor hit / armor shatter (0 when idle!)
    float shakeX = 0.0f;
    float shakeY = 0.0f;
    float shakeRotY = 0.0f;
    if (g > 0.01f) {
        const double now = state.elapsedTime;
        const double breakAge = now - state.lastArmorBreakAt;
        const double hitAge = (std::min)(now - state.lastHealthHitAt, now - state.lastArmorHitAt);
        const bool isBreak = (breakAge >= 0.0 && breakAge < 0.28);
        const double activeAge = isBreak ? breakAge : hitAge;
        const double dur = isBreak ? 0.28 : 0.19;
        if (activeAge >= 0.0 && activeAge < dur) {
            float u = static_cast<float>(activeAge / dur);
            float env = (1.0f - u) * (1.0f - u);
            float amp = (isBreak ? 4.8f : (2.6f * Clampf(state.lastHitIntensity, 0.35f, 1.0f))) * g * env;
            float phase = static_cast<float>(activeAge) * (isBreak ? 92.0f : 78.0f);
            shakeX = std::sin(phase) * amp;
            shakeY = std::cos(phase * 1.37f) * (amp * 0.55f);
            shakeRotY = std::sin(phase * 0.85f) * (amp * 0.32f);
        }
    }

    MotionPose out{};
    out.offsetX = posX_ + shakeX;
    out.offsetY = posY_ + shakeY;
    out.rotYDeg = curBaseRotY_ + rotY_ + shakeRotY;
    out.rotXDeg = (2.5f * t) + rotX_;
    return out;
}

} // namespace sdiv
