#include "render/tactical_overlay.h"
#include "adapters/server_bridge.h"
#include "core/cvars.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace sdiv {

namespace {

constexpr const char* kOverlayVertSrc = R"glsl(#version 330 core
void main() {
    vec2 pos = vec2((gl_VertexID == 1) ? 3.0 : -1.0, (gl_VertexID == 2) ? 3.0 : -1.0);
    gl_Position = vec4(pos, 0.0, 1.0);
}
)glsl";

constexpr const char* kOverlayFragSrc = R"glsl(#version 330 core
uniform vec2 uViewport;
uniform float uDpScale;
uniform float uTime;

uniform int uShowAmmoArc;
uniform float uClipRatio;
uniform int uLowAmmo;
uniform int uEmptyAmmo;
uniform int uIsReloading;
uniform float uReloadProgress;
uniform float uReloadFlash;
uniform float uFireKick;
uniform int uArcPos;           // 0=BR, 1=BL, 2=TR, 3=TL, 4=R, 5=L, 6=T, 7=B
uniform float uArcRadius;
uniform float uArcThick;
uniform vec4 uArcColor;        // rgb + alpha

uniform int uShowCrosshair;
uniform int uCrosshairStyle;   // 0=Cross, 1=Dot, 2=Brackets, 3=Circle, 4=T-Shape
uniform float uCrosshairGap;
uniform float uCrosshairSize;
uniform float uCrosshairThick;
uniform int uCrosshairDot;
uniform int uCrosshairOutline;
uniform vec4 uCrosshairColor;  // rgb + alpha

uniform float uHmAlpha;
uniform float uHmSpread;
uniform int uHmStyle;          // 0=Division X, 1=Heavy Double, 2=Minimal Fine
uniform int uHmKill;
uniform vec3 uHmColor;

uniform int uDmgCount;
uniform vec4 uDmgHits[6];   // x=angleRad (screen coords, y down), y=alpha, z=radiusDp, w=halfSpanRad
uniform float uDmgFlash[6]; // 0..1 white-hot impact flash

uniform float uPulseProgress; // 0..1 expanding SHD Watch / Armor Shatter radial ring (<=0 off)
uniform vec3 uPulseColor;

uniform float uVignetteAlpha; // 0..0.65 subtle screen-edge critical HP / armor-shatter vignette
uniform vec3 uVignetteColor;

out vec4 outColor;

const float PI = 3.14159265359;
const float TWO_PI = 6.28318530718;

float wrapAngleDiff(float a, float b) {
    float d = a - b;
    return atan(sin(d), cos(d));
}

// Signed distance to a circular arc centered at origin (p in dp, y pointing downward)
float sdArc(vec2 p, float radius, float halfWidth, float centerAngle, float halfSpan) {
    float r = length(p);
    float ang = atan(p.y, p.x);
    float dAng = abs(wrapAngleDiff(ang, centerAngle));
    if (dAng <= halfSpan) {
        return abs(r - radius) - halfWidth;
    }
    // Distance to nearest arc endpoint for crisp rounded/tapered caps
    float signSide = (wrapAngleDiff(ang, centerAngle) >= 0.0) ? 1.0 : -1.0;
    float endAng = centerAngle + signSide * halfSpan;
    vec2 endPt = vec2(cos(endAng), sin(endAng)) * radius;
    return length(p - endPt) - halfWidth;
}

// Signed distance to an axis-aligned box centered at c
float sdBox(vec2 p, vec2 c, vec2 halfSize) {
    vec2 d = abs(p - c) - halfSize;
    return length(max(d, 0.0)) + min(max(d.x, d.y), 0.0);
}

// Porter-Duff premultiplied alpha over blend
vec4 over(vec4 dst, vec4 src) {
    vec4 pSrc = vec4(src.rgb * src.a, src.a);
    return pSrc + dst * (1.0 - pSrc.a);
}

void main() {
    // Convert gl_FragCoord (origin bottom-left, y up) to center-relative dp (origin screen center, y down)
    vec2 screenPx = vec2(gl_FragCoord.x, uViewport.y - gl_FragCoord.y);
    vec2 centerPx = uViewport * 0.5;
    vec2 p = (screenPx - centerPx) / max(uDpScale, 0.5);
    float aa = 1.0 / max(uDpScale, 0.5);

    vec4 col = vec4(0.0);

    // Optional restrained screen-edge low-HP / armor-shatter vignette (evaluated cheaply across viewport)
    if (uVignetteAlpha > 0.002) {
        vec2 ndc = (screenPx / max(uViewport, vec2(1.0))) * 2.0 - 1.0;
        float rEdge = length(ndc * vec2(0.90, 1.04));
        float vMask = smoothstep(0.58, 1.38, rEdge);
        float va = vMask * vMask * uVignetteAlpha;
        if (va > 0.002) {
            col = over(col, vec4(uVignetteColor, va));
        }
    }

    // Early exit outside central tactical zone (massive GPU savings when vignette is off or outer rim only)
    if (dot(p, p) > 135.0 * 135.0) {
        if (col.a <= 0.002) {
            discard;
        }
        outColor = col;
        return;
    }

    // -----------------------------------------------------------------------
    // 1. Directional Damage Arcs (Division 2 snap-in tapered crimson arcs)
    // -----------------------------------------------------------------------
    for (int i = 0; i < 6; ++i) {
        if (i >= uDmgCount) break;
        vec4 hit = uDmgHits[i];
        float hitAlpha = hit.y;
        if (hitAlpha <= 0.005) continue;

        float r = length(p);
        float ang = atan(p.y, p.x);
        float dAng = abs(wrapAngleDiff(ang, hit.x));
        float halfSpan = hit.w;

        if (dAng < halfSpan + 0.14 && abs(r - hit.z) < 16.0) {
            // Taper width smoothly toward arc tips for sharp Division 2 chevron feel
            float tNorm = clamp(dAng / max(halfSpan, 0.01), 0.0, 1.0);
            float taper = smoothstep(1.0, 0.08, tNorm);
            float halfW = mix(0.6, 3.4, taper);

            float dCore = sdArc(p, hit.z, halfW, hit.x, halfSpan);
            float maskCore = 1.0 - smoothstep(-aa, aa, dCore);
            float maskGlow = (1.0 - smoothstep(0.0, 7.5, dCore)) * 0.42;

            vec3 crimson = vec3(1.0, 0.16, 0.12);
            vec3 hot = vec3(1.0, 0.92, 0.86);
            vec3 arcRgb = mix(crimson, hot, uDmgFlash[i] * 0.82);

            if (maskGlow > 0.001) {
                col = over(col, vec4(crimson, maskGlow * hitAlpha));
            }
            if (maskCore > 0.001) {
                col = over(col, vec4(arcRgb, maskCore * hitAlpha * 0.94));
            }
        }
    }

    // -----------------------------------------------------------------------
    // 2. Customizable Reticle Magazine Arc (8 Positions) & 360-deg Reload Ring (#7)
    // -----------------------------------------------------------------------
    if (uShowAmmoArc != 0) {
        vec3 arcBaseCol = uArcColor.rgb;
        float arcA = uArcColor.a;
        if (uIsReloading != 0) {
            // 360-degree clockwise reload ring starting from 12 o'clock (-PI/2)
            float ringR = uArcRadius + 1.0;
            float trackW = max(1.0, uArcThick * 0.85);
            float progW = uArcThick * 1.15;

            float dTrack = abs(length(p) - ringR) - trackW;
            float trackShadow = 1.0 - smoothstep(0.0, 2.5, dTrack);
            float trackMask = 1.0 - smoothstep(-aa, aa, dTrack);
            col = over(col, vec4(vec3(0.03, 0.05, 0.07), trackShadow * 0.35 * arcA));
            col = over(col, vec4(vec3(0.08, 0.11, 0.15), trackMask * 0.58 * arcA));

            float prog = clamp(uReloadProgress, 0.005, 1.0);
            float startAng = -PI * 0.5;
            float span = prog * TWO_PI;
            float centerAng = startAng + span * 0.5;
            float dProg = sdArc(p, ringR, progW, centerAng, span * 0.5);
            float progMask = 1.0 - smoothstep(-aa, aa, dProg);
            float progGlow = (1.0 - smoothstep(0.0, 4.5, dProg)) * 0.35;

            col = over(col, vec4(arcBaseCol, progGlow * 0.85 * arcA));
            col = over(col, vec4(mix(arcBaseCol, vec3(1.0), 0.15), progMask * 0.96 * arcA));

            // Crisp bright white leading spark at the tip of the reload progress arc
            float tipAng = startAng + span;
            vec2 tipPt = vec2(cos(tipAng), sin(tipAng)) * ringR;
            float dTip = length(p - tipPt) - (progW + 0.4);
            float tipMask = 1.0 - smoothstep(-aa, aa, dTip);
            col = over(col, vec4(vec3(1.0, 0.98, 0.92), tipMask * 0.98 * arcA));
        } else {
            // 8-direction customizable crescent magazine gauge
            float arcR = uArcRadius + uFireKick * 1.6 + uReloadFlash * 3.0;
            float halfW = uArcThick + uReloadFlash * 0.8;
            float startAng = 0.21;
            float endAng = 1.43;
            if (uArcPos == 1) { startAng = PI - 1.43; endAng = PI - 0.21; }                // BL
            else if (uArcPos == 2) { startAng = -1.43; endAng = -0.21; }                   // TR
            else if (uArcPos == 3) { startAng = -PI + 0.21; endAng = -PI + 1.43; }         // TL
            else if (uArcPos == 4) { startAng = -0.61; endAng = 0.61; }                    // Right
            else if (uArcPos == 5) { startAng = PI - 0.61; endAng = PI + 0.61; }           // Left
            else if (uArcPos == 6) { startAng = -PI * 0.5 - 0.61; endAng = -PI * 0.5 + 0.61; } // Top
            else if (uArcPos == 7) { startAng = PI * 0.5 - 0.61; endAng = PI * 0.5 + 0.61; }   // Bottom

            float fullSpan = endAng - startAng;
            float midAng = 0.5 * (startAng + endAng);

            // Subtle dark backdrop groove
            float dBg = sdArc(p, arcR, halfW + 0.7, midAng, fullSpan * 0.5);
            float bgMask = 1.0 - smoothstep(-aa, aa, dBg);
            col = over(col, vec4(vec3(0.04, 0.06, 0.09), bgMask * 0.56 * arcA));

            // Remaining magazine fill
            float ratio = clamp(uClipRatio, 0.0, 1.0);
            if (ratio > 0.005) {
                float fillSpan = fullSpan * ratio;
                float fillStart = endAng - fillSpan;
                float fillMid = fillStart + fillSpan * 0.5;
                float dFill = sdArc(p, arcR, halfW, fillMid, fillSpan * 0.5);
                float fillMask = 1.0 - smoothstep(-aa, aa, dFill);
                float fillGlow = (1.0 - smoothstep(0.0, 4.2, dFill)) * 0.30;

                vec3 alertRed = vec3(1.0, 0.22, 0.18);
                float pulse = 0.5 + 0.5 * sin(uTime * 11.0);
                vec3 baseCol = (uLowAmmo != 0) ? mix(alertRed, vec3(1.0, 0.45, 0.25), pulse * 0.45) : arcBaseCol;
                baseCol = mix(baseCol, vec3(1.0), clamp(uFireKick * 0.28 + uReloadFlash * 0.85, 0.0, 1.0));

                col = over(col, vec4(baseCol, fillGlow * (0.75 + uReloadFlash * 0.6) * arcA));
                col = over(col, vec4(baseCol, fillMask * 0.95 * arcA));
            } else if (uEmptyAmmo != 0) {
                float pulse = 0.35 + 0.55 * (0.5 + 0.5 * sin(uTime * 12.0));
                float dEmpty = sdArc(p, arcR, halfW, midAng, fullSpan * 0.5);
                float emptyMask = 1.0 - smoothstep(-aa, aa, dEmpty);
                col = over(col, vec4(vec3(1.0, 0.20, 0.16), emptyMask * pulse * arcA));
            }
        }
    }

    // -----------------------------------------------------------------------
    // 3. Native Customizable SDF Crosshair (#5: 5 Styles + Full Parameters)
    // -----------------------------------------------------------------------
    if (uShowCrosshair != 0) {
        float gap = uCrosshairGap;
        float len = uCrosshairSize;
        float halfW = uCrosshairThick;
        float halfL = len * 0.5;

        float dAll = 1000.0;
        if (uCrosshairDot != 0 || uCrosshairStyle == 1) {
            float dotR = max(1.1, halfW + 0.55);
            dAll = min(dAll, length(p) - dotR);
        }

        if (uCrosshairStyle == 0) {
            // Classic Division 2 4-way Cross
            float dR = sdBox(p, vec2(gap + halfL, 0.0), vec2(halfL, halfW));
            float dL = sdBox(p, vec2(-(gap + halfL), 0.0), vec2(halfL, halfW));
            float dD = sdBox(p, vec2(0.0, gap + halfL), vec2(halfW, halfL));
            float dU = sdBox(p, vec2(0.0, -(gap + halfL)), vec2(halfW, halfL));
            dAll = min(dAll, min(min(dR, dL), min(dD, dU)));
        } else if (uCrosshairStyle == 2) {
            // Tactical Brackets [ . ] (left & right vertical hooks)
            float bx = gap + 3.0;
            float bh = max(4.5, len * 0.72);
            float hook = max(2.2, len * 0.36);
            float dLv = sdBox(p, vec2(-bx, 0.0), vec2(halfW, bh));
            float dRv = sdBox(p, vec2(bx, 0.0), vec2(halfW, bh));
            float dLt = sdBox(p, vec2(-bx + hook * 0.5, -bh), vec2(hook * 0.5 + halfW, halfW));
            float dLb = sdBox(p, vec2(-bx + hook * 0.5, bh), vec2(hook * 0.5 + halfW, halfW));
            float dRt = sdBox(p, vec2(bx - hook * 0.5, -bh), vec2(hook * 0.5 + halfW, halfW));
            float dRb = sdBox(p, vec2(bx - hook * 0.5, bh), vec2(hook * 0.5 + halfW, halfW));
            dAll = min(dAll, min(min(dLv, dRv), min(min(dLt, dLb), min(dRt, dRb))));
        } else if (uCrosshairStyle == 3) {
            // Precision Circle Ring + optional dot
            float ringR = gap + len * 0.65;
            float dRing = abs(length(p) - ringR) - halfW;
            dAll = min(dAll, dRing);
        } else if (uCrosshairStyle == 4) {
            // Headshot T-Shape (Left, Right, Bottom — open top sightline)
            float dR = sdBox(p, vec2(gap + halfL, 0.0), vec2(halfL, halfW));
            float dL = sdBox(p, vec2(-(gap + halfL), 0.0), vec2(halfL, halfW));
            float dD = sdBox(p, vec2(0.0, gap + halfL), vec2(halfW, halfL));
            dAll = min(dAll, min(min(dR, dL), dD));
        }

        vec3 crossCol = uCrosshairColor.rgb;
        if (uIsReloading != 0) {
            crossCol = mix(crossCol, vec3(1.0, 0.72, 0.42), 0.65);
        } else if (uLowAmmo != 0) {
            crossCol = mix(crossCol, vec3(1.0, 0.48, 0.40), 0.45);
        }

        if (uCrosshairOutline != 0) {
            float outlineMask = 1.0 - smoothstep(-aa, aa, dAll - 0.95);
            col = over(col, vec4(vec3(0.02, 0.03, 0.04), outlineMask * 0.68 * uCrosshairColor.a));
        }
        float coreMask = 1.0 - smoothstep(-aa, aa, dAll);
        col = over(col, vec4(crossCol, coreMask * uCrosshairColor.a));
    }

    // -----------------------------------------------------------------------
    // 4. Native GLSL SDF Hitmarker (#6: 45-deg Crisp X + Kill Double-Bar)
    // -----------------------------------------------------------------------
    if (uHmAlpha > 0.005) {
        // Rotate coordinates by 45 degrees so diagonal ticks become simple axis boxes
        vec2 rp = vec2(p.x + p.y, -p.x + p.y) * 0.70710678;
        float hmLen = (uHmStyle == 2) ? 5.2 : ((uHmStyle == 1) ? 7.6 : 6.4);
        float hmHalfW = (uHmStyle == 2) ? 0.72 : ((uHmStyle == 1) ? 1.15 : 0.92);
        float hmGap = uHmSpread;
        float hmHalfL = hmLen * 0.5;

        float dR = sdBox(rp, vec2(hmGap + hmHalfL, 0.0), vec2(hmHalfL, hmHalfW));
        float dL = sdBox(rp, vec2(-(hmGap + hmHalfL), 0.0), vec2(hmHalfL, hmHalfW));
        float dD = sdBox(rp, vec2(0.0, hmGap + hmHalfL), vec2(hmHalfW, hmHalfL));
        float dU = sdBox(rp, vec2(0.0, -(hmGap + hmHalfL)), vec2(hmHalfW, hmHalfL));
        float dHm = min(min(dR, dL), min(dD, dU));

        // Kill shot or Heavy Double style adds secondary outer parallel chevrons
        if (uHmKill != 0 || uHmStyle == 1) {
            float g2 = hmGap + hmLen + 3.0;
            float l2 = (uHmKill != 0) ? 4.2 : 3.2;
            float hl2 = l2 * 0.5;
            float d2R = sdBox(rp, vec2(g2 + hl2, 0.0), vec2(hl2, hmHalfW * 0.9));
            float d2L = sdBox(rp, vec2(-(g2 + hl2), 0.0), vec2(hl2, hmHalfW * 0.9));
            float d2D = sdBox(rp, vec2(0.0, g2 + hl2), vec2(hmHalfW * 0.9, hl2));
            float d2U = sdBox(rp, vec2(0.0, -(g2 + hl2)), vec2(hmHalfW * 0.9, hl2));
            dHm = min(dHm, min(min(d2R, d2L), min(d2D, d2U)));
        }

        float hmOutline = 1.0 - smoothstep(-aa, aa, dHm - 0.95);
        float hmCore = 1.0 - smoothstep(-aa, aa, dHm);
        col = over(col, vec4(vec3(0.02, 0.03, 0.05), hmOutline * 0.72 * uHmAlpha));
        col = over(col, vec4(uHmColor, hmCore * 0.98 * uHmAlpha));
    }

    // -----------------------------------------------------------------------
    // 5. SHD Watch Level-Up / Armor Shatter Expanding Radial Ring Pulse
    // -----------------------------------------------------------------------
    if (uPulseProgress > 0.002 && uPulseProgress < 0.998) {
        float invP = 1.0 - uPulseProgress;
        float easeP = 1.0 - invP * invP * invP;
        float rOuter = mix(40.0, 118.0, easeP);
        float rInner = rOuter - 7.5;
        float r = length(p);
        float fade = sin(uPulseProgress * PI) * (1.0 - uPulseProgress * 0.35);

        float dRing = abs(r - rOuter) - 1.15;
        float dSub = abs(r - rInner) - 0.55;
        float mRing = 1.0 - smoothstep(-aa, aa, dRing);
        float mSub = 1.0 - smoothstep(-aa, aa, dSub);

        // 4 subtle cardinal ticks rotating gently outward on the ring
        float ang = atan(p.y, p.x);
        float modAng = abs(mod(ang + PI * 0.25, PI * 0.5) - PI * 0.25);
        float tickMask = (1.0 - smoothstep(0.012, 0.032, modAng)) *
                         (1.0 - smoothstep(-aa, aa, abs(r - rOuter) - 4.2));

        float a = clamp(mRing * 0.72 + mSub * 0.28 + tickMask * 0.55, 0.0, 1.0) * fade;
        if (a > 0.004) {
            col = over(col, vec4(uPulseColor, a));
        }
    }

    if (col.a <= 0.002) {
        discard;
    }
    outColor = col;
}
)glsl";

GLuint CompileShader(const gl::Api& api, GLenum type, const char* src, const char* label) {
    GLuint shader = api.CreateShader(type);
    if (!shader) return 0;
    api.ShaderSource(shader, 1, &src, nullptr);
    api.CompileShader(shader);
    GLint ok = 0;
    api.GetShaderiv(shader, gl::kCompileStatus, &ok);
    if (!ok) {
        GLint len = 0;
        api.GetShaderiv(shader, gl::kInfoLogLength, &len);
        std::string log(len > 0 ? len : 1, '\0');
        api.GetShaderInfoLog(shader, len, nullptr, log.data());
        Log("TacticalOverlay shader compile error (%s): %s\n", label, log.c_str());
        api.DeleteShader(shader);
        return 0;
    }
    return shader;
}

} // namespace

TacticalOverlay::~TacticalOverlay() {
    Shutdown();
}

bool TacticalOverlay::Initialize() {
    if (ready_) return true;
    if (!gl_.Load()) return false;

    gl::StateGuard guard(gl_);
    if (!CreateProgram()) {
        return false;
    }

    gl_.GenVertexArrays(1, &vao_);
    ready_ = (vao_ != 0);
    if (ready_) {
        Log("TacticalOverlay SDF renderer initialized.\n");
    }
    return ready_;
}

void TacticalOverlay::Shutdown() {
    if (!ready_) return;
    if (wglGetCurrentContext() && gl_.IsLoaded()) {
        if (vao_) {
            gl_.DeleteVertexArrays(1, &vao_);
            vao_ = 0;
        }
        if (program_) {
            gl_.DeleteProgram(program_);
            program_ = 0;
        }
    }
    ready_ = false;
}

bool TacticalOverlay::CreateProgram() {
    GLuint vs = CompileShader(gl_, gl::kVertexShader, kOverlayVertSrc, "tactical_vs");
    GLuint fs = CompileShader(gl_, gl::kFragmentShader, kOverlayFragSrc, "tactical_fs");
    if (!vs || !fs) {
        if (vs) gl_.DeleteShader(vs);
        if (fs) gl_.DeleteShader(fs);
        return false;
    }

    program_ = gl_.CreateProgram();
    gl_.AttachShader(program_, vs);
    gl_.AttachShader(program_, fs);
    gl_.LinkProgram(program_);
    gl_.DeleteShader(vs);
    gl_.DeleteShader(fs);

    GLint ok = 0;
    gl_.GetProgramiv(program_, gl::kLinkStatus, &ok);
    if (!ok) {
        GLint len = 0;
        gl_.GetProgramiv(program_, gl::kInfoLogLength, &len);
        std::string log(len > 0 ? len : 1, '\0');
        gl_.GetProgramInfoLog(program_, len, nullptr, log.data());
        Log("TacticalOverlay program link error: %s\n", log.c_str());
        gl_.DeleteProgram(program_);
        program_ = 0;
        return false;
    }

    locViewport_ = gl_.GetUniformLocation(program_, "uViewport");
    locDpScale_ = gl_.GetUniformLocation(program_, "uDpScale");
    locTime_ = gl_.GetUniformLocation(program_, "uTime");

    locShowAmmoArc_ = gl_.GetUniformLocation(program_, "uShowAmmoArc");
    locClipRatio_ = gl_.GetUniformLocation(program_, "uClipRatio");
    locLowAmmo_ = gl_.GetUniformLocation(program_, "uLowAmmo");
    locEmptyAmmo_ = gl_.GetUniformLocation(program_, "uEmptyAmmo");
    locIsReloading_ = gl_.GetUniformLocation(program_, "uIsReloading");
    locReloadProgress_ = gl_.GetUniformLocation(program_, "uReloadProgress");
    locReloadFlash_ = gl_.GetUniformLocation(program_, "uReloadFlash");
    locFireKick_ = gl_.GetUniformLocation(program_, "uFireKick");
    locArcPos_ = gl_.GetUniformLocation(program_, "uArcPos");
    locArcRadius_ = gl_.GetUniformLocation(program_, "uArcRadius");
    locArcThick_ = gl_.GetUniformLocation(program_, "uArcThick");
    locArcColor_ = gl_.GetUniformLocation(program_, "uArcColor");

    locShowCrosshair_ = gl_.GetUniformLocation(program_, "uShowCrosshair");
    locCrosshairStyle_ = gl_.GetUniformLocation(program_, "uCrosshairStyle");
    locCrosshairGap_ = gl_.GetUniformLocation(program_, "uCrosshairGap");
    locCrosshairSize_ = gl_.GetUniformLocation(program_, "uCrosshairSize");
    locCrosshairThick_ = gl_.GetUniformLocation(program_, "uCrosshairThick");
    locCrosshairDot_ = gl_.GetUniformLocation(program_, "uCrosshairDot");
    locCrosshairOutline_ = gl_.GetUniformLocation(program_, "uCrosshairOutline");
    locCrosshairColor_ = gl_.GetUniformLocation(program_, "uCrosshairColor");

    locHmAlpha_ = gl_.GetUniformLocation(program_, "uHmAlpha");
    locHmSpread_ = gl_.GetUniformLocation(program_, "uHmSpread");
    locHmStyle_ = gl_.GetUniformLocation(program_, "uHmStyle");
    locHmKill_ = gl_.GetUniformLocation(program_, "uHmKill");
    locHmColor_ = gl_.GetUniformLocation(program_, "uHmColor");

    locDmgCount_ = gl_.GetUniformLocation(program_, "uDmgCount");
    locDmgHits_ = gl_.GetUniformLocation(program_, "uDmgHits");
    locDmgFlash_ = gl_.GetUniformLocation(program_, "uDmgFlash");

    locPulseProgress_ = gl_.GetUniformLocation(program_, "uPulseProgress");
    locPulseColor_ = gl_.GetUniformLocation(program_, "uPulseColor");
    locVignetteAlpha_ = gl_.GetUniformLocation(program_, "uVignetteAlpha");
    locVignetteColor_ = gl_.GetUniformLocation(program_, "uVignetteColor");
    return true;
}

void TacticalOverlay::Render(int viewportWidth, int viewportHeight, const HudState& state) {
    if (!ready_ || viewportWidth <= 0 || viewportHeight <= 0) return;
    if (state.spectator) return;

    const bool showAmmoArc = IsCrosshairAmmoEnabled() && state.hasActiveWeapon && state.clip >= 0;
    const bool showCrosshair = IsDivisionCrosshairEnabled();
    const bool showDmg = IsDamageArcEnabled();

    // Build active directional damage arcs in screen polar coordinates
    float dmgData[HudState::kMaxDamageHits * 4] = {};
    float dmgFlash[HudState::kMaxDamageHits] = {};
    int dmgCount = 0;

    if (showDmg) {
        const float now = static_cast<float>(state.elapsedTime);
        for (const auto& hit : state.damageHits) {
            if (!hit.active || !hit.hasOrigin) continue;
            float age = now - hit.startTime;
            if (age < 0.0f || age >= hit.duration) continue;

            float dx = hit.origin[0] - state.viewOrg[0];
            float dy = hit.origin[1] - state.viewOrg[1];
            float dz = hit.origin[2] - state.viewOrg[2];
            float fwdDot = dx * state.viewForward[0] + dy * state.viewForward[1] + dz * state.viewForward[2];
            float rightDot = dx * state.viewRight[0] + dy * state.viewRight[1] + dz * state.viewRight[2];
            if (std::fabs(fwdDot) + std::fabs(rightDot) < 0.001f) continue;

            // Screen polar angle (x right, y down): front -> -PI/2 (top), right -> 0, behind -> +PI/2 (bottom)
            float angleRad = std::atan2(-fwdDot, rightDot);

            // Division 2 impact snap-in animation (outer 76dp -> resting 58dp in first 0.13s)
            float snapT = std::clamp(age / 0.13f, 0.0f, 1.0f);
            float easeOut = 1.0f - (1.0f - snapT) * (1.0f - snapT) * (1.0f - snapT);
            float radiusDp = 76.0f - 18.0f * easeOut;

            // Fade curve: rapid pop-in, brief hold, smooth quadratic fade-out
            float fadeIn = std::clamp(age / 0.045f, 0.0f, 1.0f);
            float remain = 1.0f - std::clamp((age - 0.15f) / (std::max)(0.2f, hit.duration - 0.15f), 0.0f, 1.0f);
            float alpha = fadeIn * remain * remain;
            float flash = 1.0f - std::clamp(age / 0.16f, 0.0f, 1.0f);
            float halfSpan = 0.24f + 0.16f * hit.intensity;

            dmgData[dmgCount * 4 + 0] = angleRad;
            dmgData[dmgCount * 4 + 1] = alpha;
            dmgData[dmgCount * 4 + 2] = radiusDp;
            dmgData[dmgCount * 4 + 3] = halfSpan;
            dmgFlash[dmgCount] = flash;
            ++dmgCount;
        }
    }

    // Compute active SDF Hitmarker animation (#6)
    float hmAlpha = 0.0f;
    float hmSpread = 5.5f;
    int hmKill = 0;
    float hmR = 0.98f, hmG = 0.98f, hmB = 1.0f;
    if (IsHitmarkerEnabled() && state.hitmarker.active) {
        float age = static_cast<float>(state.elapsedTime - state.hitmarker.startTime);
        float dur = (std::max)(0.12f, state.hitmarker.duration);
        if (age >= 0.0f && age < dur) {
            float t = age / dur;
            float snap = 1.0f - (1.0f - std::clamp(age / 0.08f, 0.0f, 1.0f)) *
                                (1.0f - std::clamp(age / 0.08f, 0.0f, 1.0f));
            hmSpread = (state.hitmarker.isKill ? 5.0f : 4.5f) + snap * (state.hitmarker.isKill ? 6.2f : 4.0f);
            hmAlpha = (t < 0.25f) ? 1.0f : std::clamp(1.0f - (t - 0.25f) / 0.75f, 0.0f, 1.0f);
            hmKill = state.hitmarker.isKill ? 1 : 0;
            if (state.hitmarker.isKill) {
                hmR = 1.0f; hmG = 0.24f; hmB = 0.20f; // Crimson kill confirmation
            } else if (state.hitmarker.isCrit) {
                hmR = 1.0f; hmG = 0.64f; hmB = 0.14f; // SHD gold-orange crit/headshot
            } else if (state.hitmarker.isAlly) {
                hmR = 0.30f; hmG = 0.94f; hmB = 0.56f; // Emerald ally hit
            }
        }
    }

    // Expanding SHD Watch Banner/Level-Up ring (golden-orange, 1.05s) or Armor Shatter ring (ice-blue, 0.38s)
    float pulseProgress = 0.0f;
    float pulseR = 1.0f, pulseG = 0.62f, pulseB = 0.16f;
    if (IsBridgeEnabled()) {
        double age = state.elapsedTime - ServerBridge::Instance().GetBannerPulseStartAt();
        if (age >= 0.0 && age < 1.05) {
            pulseProgress = static_cast<float>(age / 1.05);
            pulseR = 1.00f; pulseG = 0.68f; pulseB = 0.18f;
        }
    }
    if (pulseProgress <= 0.0f && GetGlitchStrength() > 0.01f) {
        double brkAge = state.elapsedTime - state.lastArmorBreakAt;
        if (brkAge >= 0.0 && brkAge < 0.38) {
            pulseProgress = static_cast<float>(brkAge / 0.38);
            pulseR = 0.66f; pulseG = 0.92f; pulseB = 1.00f; // Ice-blue armor shatter pulse (#AEEBFF)
        }
    }

    // Subtle Division 2 screen-edge critical HP breathing vignette / armor-shatter ice-cyan sweep
    float vigAlpha = 0.0f;
    float vigR = 0.96f, vigG = 0.14f, vigB = 0.12f;
    if (IsVignetteEnabled() && !state.hideCombatHud && !state.spectator && state.health > 0) {
        const float maxVig = GetVignetteAlpha();
        const int baseHp = (std::max)(1, GetBaseMaxHealth());
        if (state.health * 100 <= baseHp * 25) {
            const float wave = 0.5f + 0.5f * std::sin(static_cast<float>(state.elapsedTime) * 6.4f);
            vigAlpha = maxVig * (0.26f + 0.28f * wave);
            vigR = 0.95f; vigG = 0.12f; vigB = 0.10f;
        }
        const float brkAge = static_cast<float>(state.elapsedTime - state.lastArmorBreakAt);
        if (brkAge >= 0.0f && brkAge < 0.55f) {
            const float bt = 1.0f - (brkAge / 0.55f);
            const float shA = maxVig * bt * bt * 0.52f;
            if (shA > vigAlpha) {
                vigAlpha = shA;
                vigR = 0.36f; vigG = 0.86f; vigB = 1.00f;
            }
        }
    }

    if (!showAmmoArc && !showCrosshair && dmgCount == 0 && hmAlpha <= 0.005f &&
        pulseProgress <= 0.002f && vigAlpha <= 0.002f) {
        return;
    }

    float clipRatio = 1.0f;
    bool lowAmmo = false;
    bool emptyAmmo = false;
    if (showAmmoArc) {
        if (state.maxClip > 0) {
            clipRatio = std::clamp(static_cast<float>(state.clip) / static_cast<float>(state.maxClip), 0.0f, 1.0f);
            lowAmmo = (state.clip > 0) && (state.clip * 4 <= state.maxClip);
        } else {
            clipRatio = (state.clip > 0) ? 1.0f : 0.0f;
        }
        emptyAmmo = (state.clip == 0);
    }

    // Smooth dynamic crosshair bloom from movement speed + firing recoil (toggleable via sdiv_xhair_dynamic)
    float targetSpread = IsCrosshairDynamicEnabled()
                             ? (std::clamp(state.horizontalSpeed / 270.0f, 0.0f, 1.5f) * 5.0f + state.fireKick * 7.5f)
                             : 0.0f;
    float blend = std::clamp(state.deltaTime * 16.0f, 0.0f, 1.0f);
    smoothSpread_ += (targetSpread - smoothSpread_) * blend;
    float crosshairGap = GetCrosshairGap() + smoothSpread_;

    // Resolve 7 shared color presets (White first = index 0, SHD Orange = index 1)
    static constexpr float kReticlePalette[7][3] = {
        {0.97f, 0.98f, 1.00f}, // 0: Pure White
        {1.00f, 0.56f, 0.12f}, // 1: SHD Orange
        {0.28f, 0.96f, 0.48f}, // 2: Neon Green
        {0.24f, 0.90f, 1.00f}, // 3: Tactical Cyan
        {1.00f, 0.26f, 0.22f}, // 4: Crimson Red
        {1.00f, 0.86f, 0.22f}, // 5: Bright Yellow
        {0.92f, 0.36f, 1.00f}, // 6: Neon Magenta
    };
    const float* xc = kReticlePalette[GetCrosshairColor()];
    const float* ac = kReticlePalette[GetArcColor()];

    float dpScale = std::clamp(static_cast<float>(viewportHeight) / 1080.0f, 0.65f, 2.5f);

    glViewport(0, 0, viewportWidth, viewportHeight);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(gl::kFramebufferSrgb);
    glDisable(gl::kRasterizerDiscard);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    gl_.BlendEquationSeparate(gl::kFuncAdd, gl::kFuncAdd);
    gl_.BlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

    gl_.UseProgram(program_);
    gl_.Uniform2f(locViewport_, static_cast<float>(viewportWidth), static_cast<float>(viewportHeight));
    gl_.Uniform1f(locDpScale_, dpScale);
    gl_.Uniform1f(locTime_, static_cast<float>(state.elapsedTime));

    gl_.Uniform1i(locShowAmmoArc_, showAmmoArc ? 1 : 0);
    gl_.Uniform1f(locClipRatio_, clipRatio);
    gl_.Uniform1i(locLowAmmo_, lowAmmo ? 1 : 0);
    gl_.Uniform1i(locEmptyAmmo_, emptyAmmo ? 1 : 0);
    gl_.Uniform1i(locIsReloading_, state.isReloading ? 1 : 0);
    gl_.Uniform1f(locReloadProgress_, state.reloadProgress);
    gl_.Uniform1f(locReloadFlash_, state.reloadFinishFlash);
    gl_.Uniform1f(locFireKick_, state.fireKick);
    gl_.Uniform1i(locArcPos_, GetArcPos());
    gl_.Uniform1f(locArcRadius_, GetArcRadius());
    gl_.Uniform1f(locArcThick_, GetArcThick());
    gl_.Uniform4f(locArcColor_, ac[0], ac[1], ac[2], GetArcAlpha());

    gl_.Uniform1i(locShowCrosshair_, showCrosshair ? 1 : 0);
    gl_.Uniform1i(locCrosshairStyle_, GetCrosshairStyle());
    gl_.Uniform1f(locCrosshairGap_, crosshairGap);
    gl_.Uniform1f(locCrosshairSize_, GetCrosshairSize());
    gl_.Uniform1f(locCrosshairThick_, GetCrosshairThick());
    gl_.Uniform1i(locCrosshairDot_, IsCrosshairDotEnabled() ? 1 : 0);
    gl_.Uniform1i(locCrosshairOutline_, IsCrosshairOutlineEnabled() ? 1 : 0);
    gl_.Uniform4f(locCrosshairColor_, xc[0], xc[1], xc[2], GetCrosshairAlpha());

    gl_.Uniform1f(locHmAlpha_, hmAlpha);
    gl_.Uniform1f(locHmSpread_, hmSpread);
    gl_.Uniform1i(locHmStyle_, GetHitmarkerStyle());
    gl_.Uniform1i(locHmKill_, hmKill);
    gl_.Uniform3f(locHmColor_, hmR, hmG, hmB);

    gl_.Uniform1i(locDmgCount_, dmgCount);
    if (dmgCount > 0) {
        gl_.Uniform4fv(locDmgHits_, dmgCount, dmgData);
        gl_.Uniform1fv(locDmgFlash_, dmgCount, dmgFlash);
    }

    gl_.Uniform1f(locPulseProgress_, pulseProgress);
    gl_.Uniform3f(locPulseColor_, pulseR, pulseG, pulseB);
    gl_.Uniform1f(locVignetteAlpha_, vigAlpha);
    gl_.Uniform3f(locVignetteColor_, vigR, vigG, vigB);

    gl_.BindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

} // namespace sdiv
