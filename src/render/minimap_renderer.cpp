#include "render/minimap_renderer.h"
#include "core/cvars.h"
#include "core/plugin.h"
#include "data/usermsg_hook.h"
#include "data/world_tracker.h"

#include <event_api.h>
#include <pm_defs.h>
#include <pmtrace.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace sdiv {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;
constexpr float kDeg2Rad = kPi / 180.0f;

constexpr const char* kDiscVsSrc = R"glsl(#version 330 core
layout(location = 0) in vec2 inPos;
uniform vec2 uViewport;
uniform vec2 uCenter;
uniform float uRadius;
out vec2 vLocal; // normalized [-1..+1] where +Y is UP (forward)

void main() {
    vec2 px = uCenter + inPos * (uRadius + 6.0);
    vec2 ndc = (px / max(uViewport, vec2(1.0))) * 2.0 - 1.0;
    ndc.y = -ndc.y;
    gl_Position = vec4(ndc, 0.0, 1.0);
    vLocal = vec2(inPos.x, -inPos.y) * ((uRadius + 6.0) / max(uRadius, 1.0));
}
)glsl";

constexpr const char* kDiscFsSrc = R"glsl(#version 330 core
in vec2 vLocal;
uniform float uRadius;
uniform float uYawRad;
uniform float uConflict;
uniform float uTime;
uniform float uSectors[8];
out vec4 outColor;

void main() {
    float r = length(vLocal);
    float pxStep = 1.4 / max(uRadius, 1.0);
    float discMask = 1.0 - smoothstep(1.0 - pxStep, 1.0 + pxStep, r);
    if (discMask <= 0.002) discard;

    // Division 2 translucent circular dark-slate radar base
    vec3 col = mix(vec3(0.055, 0.078, 0.112), vec3(0.032, 0.048, 0.072), smoothstep(0.0, 1.0, r));
    float alpha = 0.56 * discMask;

    // Subtle concentric range rings (0.5 = 20m, 0.99 = 40m bezel)
    float midRing = 1.0 - smoothstep(0.0, pxStep * 1.15, abs(r - 0.50));
    col = mix(col, vec3(0.75, 0.85, 0.96), midRing * 0.24);
    alpha = max(alpha, midRing * 0.32 * discMask);

    // Subtle crosshair ticks at center
    float crossH = (1.0 - smoothstep(0.0, pxStep * 0.9, abs(vLocal.y))) * step(r, 0.94) * step(0.12, r);
    float crossV = (1.0 - smoothstep(0.0, pxStep * 0.9, abs(vLocal.x))) * step(r, 0.94) * step(0.12, r);
    float crossMask = max(crossH, crossV) * 0.10;
    col += vec3(0.75, 0.86, 0.98) * crossMask;

    // Forward FOV vision cone pointing UP (+Y)
    float angFromUp = atan(vLocal.x, vLocal.y); // 0 = up, +right, -left
    float coneMask = (1.0 - smoothstep(0.54, 0.68, abs(angFromUp))) * (1.0 - smoothstep(0.12, 0.95, r));
    col += vec3(0.60, 0.82, 1.0) * coneMask * 0.14;
    alpha += coneMask * 0.07 * discMask;

    // 8 Division 2 Crimson Directional Threat Sectors (matching Ref 2 red outer wedges!)
    // Map angFromUp [-pi..pi] to 8 sectors (0 = ahead, clockwise every 45 deg)
    float cwDeg = mod(degrees(angFromUp) + 360.0 + 22.5, 360.0);
    int sIdx = int(floor(cwDeg / 45.0)) & 7;
    float sLocal = abs(fract(cwDeg / 45.0) - 0.5) * 2.0; // 0 at center, 1 at edge
    float sEdge = 1.0 - smoothstep(0.84, 0.98, sLocal);
    float threat = uSectors[sIdx] * sEdge;
    if (threat > 0.01) {
        float pulse = 0.84 + 0.16 * sin(uTime * 5.0 + float(sIdx) * 0.9);
        float outerBand = smoothstep(0.28, 0.98, r);
        float rimBand = smoothstep(0.84, 0.98, r);
        float tAlpha = threat * (0.34 * outerBand + 0.56 * rimBand) * pulse;
        col = mix(col, vec3(1.0, 0.16, 0.14), clamp(tAlpha * 1.35, 0.0, 0.92));
        alpha = max(alpha, clamp(alpha + tAlpha * 0.65, 0.0, 0.92) * discMask);
    }

    // Crisp outer radar bezel (subtle red tint in conflict)
    float bezel = 1.0 - smoothstep(0.0, pxStep * 1.6, abs(r - 0.985));
    vec3 bezelCol = mix(vec3(0.76, 0.84, 0.92), vec3(1.0, 0.28, 0.22), uConflict * 0.72);
    col = mix(col, bezelCol, bezel * 0.78);
    alpha = max(alpha, bezel * 0.82);

    // Rotating North indicator notch on outer rim
    // In GoldSrc: +X is East (yaw=0), +Y is North (yaw=90 deg).
    // Relative angle of North from player forward: (90 deg - yaw) CCW -> clockwise angle from UP = yaw - 90 deg
    float northAngle = uYawRad - 1.5707963;
    vec2 northDir = vec2(sin(northAngle), cos(northAngle));
    float dNorth = length(vLocal - northDir * 0.92);
    float northDot = 1.0 - smoothstep(0.032, 0.052, dNorth);
    col = mix(col, vec3(1.0, 0.62, 0.16), northDot);
    alpha = max(alpha, northDot * 0.95);

    outColor = vec4(col * alpha, alpha);
}
)glsl";

constexpr const char* kGeomVsSrc = R"glsl(#version 330 core
layout(location = 0) in vec2 inPos;
layout(location = 1) in vec4 inCol;
uniform vec2 uViewport;
out vec4 vCol;

void main() {
    vec2 ndc = (inPos / max(uViewport, vec2(1.0))) * 2.0 - 1.0;
    ndc.y = -ndc.y;
    gl_Position = vec4(ndc, 0.0, 1.0);
    vCol = inCol;
}
)glsl";

constexpr const char* kGeomFsSrc = R"glsl(#version 330 core
in vec4 vCol;
out vec4 outColor;

void main() {
    if (vCol.a <= 0.004) discard;
    outColor = vec4(vCol.rgb * vCol.a, vCol.a);
}
)glsl";

GLuint CompileShader(const gl::Api& api, GLenum type, const char* src, const char* label) {
    GLuint s = api.CreateShader(type);
    if (!s) return 0;
    api.ShaderSource(s, 1, &src, nullptr);
    api.CompileShader(s);
    GLint ok = 0;
    api.GetShaderiv(s, gl::kCompileStatus, &ok);
    if (!ok) {
        GLint len = 0;
        api.GetShaderiv(s, gl::kInfoLogLength, &len);
        std::string log(len > 0 ? len : 1, '\0');
        api.GetShaderInfoLog(s, len, nullptr, log.data());
        Log("MinimapRenderer shader error (%s): %s\n", label, log.c_str());
        api.DeleteShader(s);
        return 0;
    }
    return s;
}

GLuint LinkProgram(const gl::Api& api, const char* vsSrc, const char* fsSrc, const char* label) {
    GLuint vs = CompileShader(api, gl::kVertexShader, vsSrc, label);
    GLuint fs = CompileShader(api, gl::kFragmentShader, fsSrc, label);
    if (!vs || !fs) {
        if (vs) api.DeleteShader(vs);
        if (fs) api.DeleteShader(fs);
        return 0;
    }
    GLuint p = api.CreateProgram();
    api.AttachShader(p, vs);
    api.AttachShader(p, fs);
    api.LinkProgram(p);
    api.DeleteShader(vs);
    api.DeleteShader(fs);

    GLint ok = 0;
    api.GetProgramiv(p, gl::kLinkStatus, &ok);
    if (!ok) {
        api.DeleteProgram(p);
        return 0;
    }
    return p;
}

// Convert world-space (dx, dy) relative to player into radar-local (rx, ry)
// where +rx is RIGHT on screen, +ry is UP (player forward) on screen.
void WorldDeltaToRadar(float dx, float dy, float yawRad, float rangeUnits, float& outRx, float& outRy) {
    float c = std::cos(yawRad);
    float s = std::sin(yawRad);
    // GoldSrc forward = (cos yaw, sin yaw), right = (sin yaw, -cos yaw)
    float fwd = dx * c + dy * s;
    float right = dx * s - dy * c;
    outRx = right / rangeUnits;
    outRy = fwd / rangeUnits;
}

} // namespace

MinimapRenderer::~MinimapRenderer() {
    Shutdown();
}

void MinimapRenderer::Reset() {
    lidarTarget_.fill(1.0f);
    lidarSmooth_.fill(1.0f);
    lidarHit_.fill(false);
    lidarCursor_ = 0;
    lastRangeUnits_ = GetMinimapRangeUnits();
    sectorAlpha_.fill(0.0f);
    conflictBlend_ = 0.0f;
    lastLidarTraceAt_ = -10.0;
}

bool MinimapRenderer::Initialize() {
    if (ready_) return true;
    if (!gl_.Load()) return false;

    gl::StateGuard guard(gl_);
    if (!CreateShaders()) {
        Shutdown();
        return false;
    }

    // Full-quad VAO for circular SDF radar disc
    static constexpr float kQuadVerts[12] = {
        -1.0f, -1.0f,  1.0f, -1.0f,  1.0f,  1.0f,
        -1.0f, -1.0f,  1.0f,  1.0f, -1.0f,  1.0f
    };
    gl_.GenVertexArrays(1, &discVao_);
    gl_.GenBuffers(1, &discVbo_);
    gl_.BindVertexArray(discVao_);
    gl_.BindBuffer(gl::kArrayBuffer, discVbo_);
    gl_.BufferData(gl::kArrayBuffer, sizeof(kQuadVerts), kQuadVerts, gl::kStaticDraw);
    gl_.EnableVertexAttribArray(0);
    gl_.VertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);

    // Dynamic VAO for LiDAR wall sonar + radar blips
    gl_.GenVertexArrays(1, &geomVao_);
    gl_.GenBuffers(1, &geomVbo_);
    gl_.BindVertexArray(geomVao_);
    gl_.BindBuffer(gl::kArrayBuffer, geomVbo_);
    gl_.BufferData(gl::kArrayBuffer, 65536, nullptr, gl::kDynamicDraw);
    gl_.EnableVertexAttribArray(0);
    gl_.VertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(GeomVert), reinterpret_cast<const void*>(offsetof(GeomVert, x)));
    gl_.EnableVertexAttribArray(1);
    gl_.VertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(GeomVert), reinterpret_cast<const void*>(offsetof(GeomVert, r)));

    Reset();
    verts_.reserve(2048);
    ready_ = true;
    Log("MinimapRenderer initialized (Division 2 Circular SDF Radar + 48-Ray LiDAR Sonar).\n");
    return true;
}

void MinimapRenderer::Shutdown() {
    if (!ready_ && !discProg_ && !geomProg_) return;
    if (wglGetCurrentContext() && gl_.IsLoaded()) {
        gl::StateGuard guard(gl_);
        if (discProg_) { gl_.DeleteProgram(discProg_); discProg_ = 0; }
        if (discVao_) { gl_.DeleteVertexArrays(1, &discVao_); discVao_ = 0; }
        if (discVbo_) { gl_.DeleteBuffers(1, &discVbo_); discVbo_ = 0; }
        if (geomProg_) { gl_.DeleteProgram(geomProg_); geomProg_ = 0; }
        if (geomVao_) { gl_.DeleteVertexArrays(1, &geomVao_); geomVao_ = 0; }
        if (geomVbo_) { gl_.DeleteBuffers(1, &geomVbo_); geomVbo_ = 0; }
    }
    ready_ = false;
}

bool MinimapRenderer::CreateShaders() {
    discProg_ = LinkProgram(gl_, kDiscVsSrc, kDiscFsSrc, "minimap_disc");
    geomProg_ = LinkProgram(gl_, kGeomVsSrc, kGeomFsSrc, "minimap_geom");
    if (!discProg_ || !geomProg_) return false;

    locDiscViewport_ = gl_.GetUniformLocation(discProg_, "uViewport");
    locDiscCenter_ = gl_.GetUniformLocation(discProg_, "uCenter");
    locDiscRadius_ = gl_.GetUniformLocation(discProg_, "uRadius");
    locDiscYawRad_ = gl_.GetUniformLocation(discProg_, "uYawRad");
    locDiscConflict_ = gl_.GetUniformLocation(discProg_, "uConflict");
    locDiscTime_ = gl_.GetUniformLocation(discProg_, "uTime");
    locDiscSectors_ = gl_.GetUniformLocation(discProg_, "uSectors");

    locGeomViewport_ = gl_.GetUniformLocation(geomProg_, "uViewport");
    return true;
}

void MinimapRenderer::SampleLidarWalls(double /*now*/, float dt) {
    if (!IsMinimapLidarEnabled()) return;
    if (!g_engfuncs.pEventAPI || !g_engfuncs.pEventAPI->EV_PlayerTrace) return;

    const auto& hud = GetHudState();
    const float rangeUnits = GetMinimapRangeUnits();
    if (std::fabs(rangeUnits - lastRangeUnits_) > 1.0f) {
        float ratio = lastRangeUnits_ / (std::max)(100.0f, rangeUnits);
        for (int i = 0; i < kLidarRays; ++i) {
            lidarTarget_[i] = std::clamp(lidarTarget_[i] * ratio, 0.03f, 1.0f);
            lidarSmooth_[i] = std::clamp(lidarSmooth_[i] * ratio, 0.03f, 1.0f);
        }
        lastRangeUnits_ = rangeUnits;
    }

    // Staggered round-robin tracing: 6 horizontal BSP rays per frame (completes full 48-ray 360 deg sweep every 8 frames)
    // Eliminates periodic 48-ray single-frame CPU spikes on complex maps!
    constexpr int kRaysPerFrame = 6;
    float start[3] = {hud.viewOrg[0], hud.viewOrg[1], hud.viewOrg[2] - 8.0f};
    for (int step = 0; step < kRaysPerFrame; ++step) {
        int i = (lidarCursor_ + step) % kLidarRays;
        float ang = static_cast<float>(i) * (kTwoPi / static_cast<float>(kLidarRays));
        float end[3] = {
            start[0] + std::cos(ang) * rangeUnits,
            start[1] + std::sin(ang) * rangeUnits,
            start[2]
        };
        pmtrace_t tr{};
        g_engfuncs.pEventAPI->EV_PlayerTrace(start, end, PM_WORLD_ONLY, -1, &tr);
        lidarTarget_[i] = std::clamp(tr.fraction, 0.03f, 1.0f);
        lidarHit_[i] = (tr.fraction < 0.99f && !tr.allsolid);
    }
    lidarCursor_ = (lidarCursor_ + kRaysPerFrame) % kLidarRays;

    float lerp = std::clamp(dt * 18.0f, 0.0f, 1.0f);
    for (int i = 0; i < kLidarRays; ++i) {
        lidarSmooth_[i] += (lidarTarget_[i] - lidarSmooth_[i]) * lerp;
    }
}

void MinimapRenderer::UpdateThreatSectors(double now, float dt) {
    const auto& hud = GetHudState();
    const auto& tracker = WorldTracker::Instance();
    const auto& radar = tracker.GetRadarState();
    const float yawRad = hud.viewAngles[1] * kDeg2Rad;
    const float rangeUnits = GetMinimapRangeUnits();
    const float nearUnits = rangeUnits * 0.35f;

    std::array<float, 8> target{};
    target.fill(0.0f);

    // 1. Authoritative server RADAR| 16-sector world-space threat bitmask (rotates smoothly at 60fps!)
    bool hasServerThreat = (radar.serverActive && (now - radar.lastSyncAt <= 3.0));
    if (hasServerThreat) {
        for (int s16 = 0; s16 < 16; ++s16) {
            if ((radar.farMask16 & (1u << s16)) == 0) continue;
            float worldAng = (static_cast<float>(s16) + 0.5f) * (kTwoPi / 16.0f);
            float dx = std::cos(worldAng);
            float dy = std::sin(worldAng);
            float rx = 0.0f, ry = 0.0f;
            WorldDeltaToRadar(dx, dy, yawRad, 1.0f, rx, ry);
            float cwDeg = std::fmod(std::atan2(rx, ry) * (180.0f / kPi) + 360.0f + 22.5f, 360.0f);
            int idx = static_cast<int>(cwDeg / 45.0f) & 7;
            target[idx] = (std::max)(target[idx], 0.72f);
        }
        for (int s8 = 0; s8 < 8; ++s8) {
            if ((radar.nearMask8 & (1u << s8)) == 0) continue;
            float worldAng = (static_cast<float>(s8) + 0.5f) * (kTwoPi / 8.0f);
            float rx = 0.0f, ry = 0.0f;
            WorldDeltaToRadar(std::cos(worldAng), std::sin(worldAng), yawRad, 1.0f, rx, ry);
            float cwDeg = std::fmod(std::atan2(rx, ry) * (180.0f / kPi) + 360.0f + 22.5f, 360.0f);
            int idx = static_cast<int>(cwDeg / 45.0f) & 7;
            target[idx] = 1.0f;
        }
    }

    // 2. Pure client-side local hostile monster scan (works on EVERY Sven Co-op server, zero server load!)
    for (const auto& h : tracker.GetLocalHostiles()) {
        if (tracker.IsEntityMarkedAllyByMobBar(h.worldPos)) continue;
        float dx = h.worldPos[0] - hud.viewOrg[0];
        float dy = h.worldPos[1] - hud.viewOrg[1];
        float d2 = dx * dx + dy * dy;
        if (d2 > rangeUnits * rangeUnits || d2 < 1.0f) continue;
        float rx = 0.0f, ry = 0.0f;
        WorldDeltaToRadar(dx, dy, yawRad, 1.0f, rx, ry);
        float cwDeg = std::fmod(std::atan2(rx, ry) * (180.0f / kPi) + 360.0f + 22.5f, 360.0f);
        int idx = static_cast<int>(cwDeg / 45.0f) & 7;
        target[idx] = (std::max)(target[idx], (d2 < nearUnits * nearUnits) ? 1.0f : 0.78f);
    }

    // 3. Instant confirmation from tracked HurtPopNumber enemy bars & PvP Rogues
    for (const auto& mb : tracker.GetMobBars()) {
        if (mb.isAlly || mb.targetRatio <= 0.01f) continue;
        float dx = mb.worldPos[0] - hud.viewOrg[0];
        float dy = mb.worldPos[1] - hud.viewOrg[1];
        float d2 = dx * dx + dy * dy;
        if (d2 > rangeUnits * rangeUnits || d2 < 1.0f) continue;
        float rx = 0.0f, ry = 0.0f;
        WorldDeltaToRadar(dx, dy, yawRad, 1.0f, rx, ry);
        float cwDeg = std::fmod(std::atan2(rx, ry) * (180.0f / kPi) + 360.0f + 22.5f, 360.0f);
        int idx = static_cast<int>(cwDeg / 45.0f) & 7;
        target[idx] = (std::max)(target[idx], (d2 < nearUnits * nearUnits) ? 1.0f : 0.78f);
    }
    for (const auto& rb : tracker.GetRadarBlips()) {
        if (!rb.isRogue) continue;
        float dx = rb.worldPos[0] - hud.viewOrg[0];
        float dy = rb.worldPos[1] - hud.viewOrg[1];
        if (dx * dx + dy * dy < 1.0f) continue;
        float rx = 0.0f, ry = 0.0f;
        WorldDeltaToRadar(dx, dy, yawRad, 1.0f, rx, ry);
        float cwDeg = std::fmod(std::atan2(rx, ry) * (180.0f / kPi) + 360.0f + 22.5f, 360.0f);
        int idx = static_cast<int>(cwDeg / 45.0f) & 7;
        target[idx] = 1.0f;
    }

    // 3. Recent incoming damage hit directions also light up radar threat sector immediately
    for (const auto& hit : hud.damageHits) {
        if (!hit.active || !hit.hasOrigin) continue;
        float age = static_cast<float>(now) - hit.startTime;
        if (age < 0.0f || age > hit.duration * 1.4f) continue;
        float dx = hit.origin[0] - hud.viewOrg[0];
        float dy = hit.origin[1] - hud.viewOrg[1];
        if (dx * dx + dy * dy < 1.0f) continue;
        float rx = 0.0f, ry = 0.0f;
        WorldDeltaToRadar(dx, dy, yawRad, 1.0f, rx, ry);
        float cwDeg = std::fmod(std::atan2(rx, ry) * (180.0f / kPi) + 360.0f + 22.5f, 360.0f);
        int idx = static_cast<int>(cwDeg / 45.0f) & 7;
        target[idx] = 1.0f;
    }

    float maxThreat = 0.0f;
    for (int i = 0; i < 8; ++i) {
        float rate = (target[i] > sectorAlpha_[i]) ? 11.0f : 3.2f;
        sectorAlpha_[i] += (target[i] - sectorAlpha_[i]) * std::clamp(dt * rate, 0.0f, 1.0f);
        if (sectorAlpha_[i] < 0.005f) sectorAlpha_[i] = 0.0f;
        maxThreat = (std::max)(maxThreat, sectorAlpha_[i]);
    }

    float goalConflict = (tracker.IsInConflict() || maxThreat > 0.25f) ? 1.0f : 0.0f;
    conflictBlend_ += (goalConflict - conflictBlend_) * std::clamp(dt * 6.0f, 0.0f, 1.0f);
}

void MinimapRenderer::PushTri(float x0, float y0, float x1, float y1, float x2, float y2,
                              float r, float g, float b, float a) {
    verts_.push_back(GeomVert{x0, y0, r, g, b, a});
    verts_.push_back(GeomVert{x1, y1, r, g, b, a});
    verts_.push_back(GeomVert{x2, y2, r, g, b, a});
}

void MinimapRenderer::PushLine(float x0, float y0, float x1, float y1, float halfThick,
                               float r, float g, float b, float a) {
    float dx = x1 - x0;
    float dy = y1 - y0;
    float len = std::hypot(dx, dy);
    if (len < 0.25f) return;
    float nx = -dy / len * halfThick;
    float ny = dx / len * halfThick;
    PushTri(x0 + nx, y0 + ny, x1 + nx, y1 + ny, x1 - nx, y1 - ny, r, g, b, a);
    PushTri(x0 + nx, y0 + ny, x1 - nx, y1 - ny, x0 - nx, y0 - ny, r, g, b, a);
}

void MinimapRenderer::PushDisc(float cx, float cy, float radius, int segs,
                               float r, float g, float b, float a) {
    for (int i = 0; i < segs; ++i) {
        float a0 = static_cast<float>(i) * (kTwoPi / static_cast<float>(segs));
        float a1 = static_cast<float>(i + 1) * (kTwoPi / static_cast<float>(segs));
        PushTri(cx, cy,
                cx + std::cos(a0) * radius, cy + std::sin(a0) * radius,
                cx + std::cos(a1) * radius, cy + std::sin(a1) * radius,
                r, g, b, a);
    }
}

void MinimapRenderer::PushDiamond(float cx, float cy, float halfSize,
                                  float r, float g, float b, float a) {
    PushTri(cx, cy - halfSize, cx + halfSize, cy, cx, cy + halfSize, r, g, b, a);
    PushTri(cx, cy - halfSize, cx, cy + halfSize, cx - halfSize, cy, r, g, b, a);
}

void MinimapRenderer::Render(int viewportWidth, int viewportHeight) {
    if (!ready_ || !IsMinimapEnabled() || viewportWidth <= 0 || viewportHeight <= 0) return;

    const auto& hud = GetHudState();
    const double now = hud.elapsedTime;
    const float dt = std::clamp(hud.deltaTime, 0.001f, 0.05f);

    SampleLidarWalls(now, dt);
    UpdateThreatSectors(now, dt);

    const float dpi = std::clamp(static_cast<float>(viewportHeight) / 1080.0f, 0.65f, 2.5f);
    const float scale = GetMinimapScale();
    const float radius = 72.0f * scale * dpi;
    const float cx = GetMinimapXPercent() * 0.01f * static_cast<float>(viewportWidth) + radius;
    const float cy = GetMinimapYPercent() * 0.01f * static_cast<float>(viewportHeight) + radius;
    const float yawRad = hud.viewAngles[1] * kDeg2Rad;

    gl::StateGuard guard(gl_);
    glViewport(0, 0, viewportWidth, viewportHeight);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(gl::kFramebufferSrgb);
    glDepthMask(GL_FALSE);

    glEnable(GL_BLEND);
    gl_.BlendEquationSeparate(gl::kFuncAdd, gl::kFuncAdd);
    gl_.BlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

    // --- Pass 1: SDF Circular Radar Disc + 8 Rotating Red Threat Wedges + Compass ---
    gl_.UseProgram(discProg_);
    gl_.Uniform2f(locDiscViewport_, static_cast<float>(viewportWidth), static_cast<float>(viewportHeight));
    gl_.Uniform2f(locDiscCenter_, cx, cy);
    gl_.Uniform1f(locDiscRadius_, radius);
    gl_.Uniform1f(locDiscYawRad_, yawRad);
    gl_.Uniform1f(locDiscConflict_, conflictBlend_);
    gl_.Uniform1f(locDiscTime_, static_cast<float>(now));
    gl_.Uniform1fv(locDiscSectors_, 8, sectorAlpha_.data());

    gl_.BindVertexArray(discVao_);
    glDrawArrays(GL_TRIANGLES, 0, 6);

    // --- Pass 2: Real-Time 48-Ray LiDAR Wall Sonar + Teammate/Rogue/Boss Blips ---
    verts_.clear();

    const float rangeUnits = GetMinimapRangeUnits();
    const float lidarAlpha = GetMinimapLidarAlpha();

    // 2a. LiDAR real-time walkable floor polygon + crisp dual-stroke wall contours & doorway corner ticks
    if (IsMinimapLidarEnabled()) {
        std::array<float, kLidarRays> px{};
        std::array<float, kLidarRays> py{};
        for (int i = 0; i < kLidarRays; ++i) {
            float worldAng = static_cast<float>(i) * (kTwoPi / static_cast<float>(kLidarRays));
            float distNorm = std::clamp(lidarSmooth_[i], 0.03f, 0.94f);
            float rx = 0.0f, ry = 0.0f;
            WorldDeltaToRadar(std::cos(worldAng) * distNorm, std::sin(worldAng) * distNorm, yawRad, 1.0f, rx, ry);
            px[i] = cx + rx * radius;
            py[i] = cy - ry * radius;
        }

        // Subtle walkable room floor fill (scaled cleanly by user lidar brightness)
        const float floorA = std::clamp(0.15f * lidarAlpha, 0.04f, 0.28f);
        for (int i = 0; i < kLidarRays; ++i) {
            int next = (i + 1) % kLidarRays;
            PushTri(cx, cy, px[i], py[i], px[next], py[next], 0.58f, 0.78f, 0.96f, floorA);
        }

        // Crisp architectural wall contour lines (outer soft glow + bright sharp core, breaking cleanly at doorways!)
        float wallThick = (std::max)(1.0f, 1.15f * dpi * scale);
        const float haloA = std::clamp(0.24f * lidarAlpha, 0.05f, 0.42f);
        const float coreA = std::clamp(0.74f * lidarAlpha, 0.20f, 0.96f);
        for (int i = 0; i < kLidarRays; ++i) {
            int next = (i + 1) % kLidarRays;
            if (!lidarHit_[i] && !lidarHit_[next]) continue;
            if (std::fabs(lidarSmooth_[i] - lidarSmooth_[next]) > 0.14f) continue;
            PushLine(px[i], py[i], px[next], py[next], wallThick * 1.85f, 0.44f, 0.74f, 0.96f, haloA);
            PushLine(px[i], py[i], px[next], py[next], wallThick, 0.90f, 0.96f, 1.0f, coreA);
        }

        // Subtle endpoint ticks on wall corners / doorway edges for unmistakable hallway readability
        const float cornerA = std::clamp(0.68f * lidarAlpha, 0.18f, 0.92f);
        for (int i = 0; i < kLidarRays; ++i) {
            if (!lidarHit_[i]) continue;
            int prev = (i + kLidarRays - 1) % kLidarRays;
            int next = (i + 1) % kLidarRays;
            bool isEdge = (!lidarHit_[prev] || std::fabs(lidarSmooth_[i] - lidarSmooth_[prev]) > 0.14f ||
                           !lidarHit_[next] || std::fabs(lidarSmooth_[i] - lidarSmooth_[next]) > 0.14f);
            if (isEdge) {
                PushDisc(px[i], py[i], wallThick * 1.45f, 6, 0.94f, 0.98f, 1.0f, cornerA);
            }
        }
    }

    // 2b. Boss / High-Threat Hostile Golden Diamonds (pure client-side + optional server RADAR|)
    const auto& tracker = WorldTracker::Instance();
    const auto& radar = tracker.GetRadarState();
    auto drawBossDiamond = [&](float dxUnits, float dyUnits) {
        float rx = 0.0f, ry = 0.0f;
        WorldDeltaToRadar(dxUnits, dyUnits, yawRad, rangeUnits, rx, ry);
        float len = std::hypot(rx, ry);
        if (len > 0.88f) {
            rx = rx / len * 0.88f;
            ry = ry / len * 0.88f;
        }
        float bx = cx + rx * radius;
        float by = cy - ry * radius;
        float dsz = 5.0f * scale * dpi;
        PushDiamond(bx, by, dsz + 1.2f * dpi, 0.08f, 0.05f, 0.02f, 0.85f);
        PushDiamond(bx, by, dsz, 1.0f, 0.78f, 0.16f, 0.96f);
    };
    int bossDrawn = 0;
    for (const auto& h : tracker.GetLocalHostiles()) {
        if (!h.isBoss || tracker.IsEntityMarkedAllyByMobBar(h.worldPos)) continue;
        float dx = h.worldPos[0] - hud.viewOrg[0];
        float dy = h.worldPos[1] - hud.viewOrg[1];
        if (dx * dx + dy * dy > rangeUnits * rangeUnits) continue;
        drawBossDiamond(dx, dy);
        if (++bossDrawn >= 6) break;
    }
    if (bossDrawn == 0 && radar.serverActive && (now - radar.lastSyncAt <= 3.0)) {
        for (const auto& bp : radar.bossOffsetsMeters) {
            drawBossDiamond(bp.first * 40.0f, bp.second * 40.0f);
        }
    }

    // 2c. Teammates (Squad-Matched Color Dots), Downed Med-Pulse Beacons & PvP Rogue Agents
    const float roguePulse = 0.75f + 0.25f * std::sin(static_cast<float>(now) * 6.0f);
    const float downPulse = 0.55f + 0.45f * std::sin(static_cast<float>(now) * 6.8f);
    const int squadColorMode = GetAllyGlowColorMode();
    for (const auto& blip : tracker.GetRadarBlips()) {
        float dx = blip.worldPos[0] - hud.viewOrg[0];
        float dy = blip.worldPos[1] - hud.viewOrg[1];
        float rx = 0.0f, ry = 0.0f;
        WorldDeltaToRadar(dx, dy, yawRad, rangeUnits, rx, ry);
        float len = std::hypot(rx, ry);
        bool clamped = false;
        if (len > 0.90f) {
            rx = rx / len * 0.90f;
            ry = ry / len * 0.90f;
            clamped = true;
        }
        float bx = cx + rx * radius;
        float by = cy - ry * radius;
        float dotR = (clamped ? 3.5f : 4.4f) * scale * dpi;

        if (blip.isRogue) {
            PushDisc(bx, by, dotR + 1.5f * dpi, 12, 0.12f, 0.02f, 0.02f, 0.82f);
            PushDisc(bx, by, dotR, 12, 1.0f, 0.18f, 0.15f, 0.96f * roguePulse);
        } else if (blip.isAlive) {
            // Sync living teammate radar dot color with the 10-color squad palette / ally color mode
            SquadColorRgb sc = (blip.playerIndex >= 1 && blip.playerIndex <= 32)
                                   ? WorldTracker::GetSquadColor(blip.playerIndex, squadColorMode)
                                   : SquadColorRgb{92, 224, 255, "#5CE0FF"};
            const float sr = static_cast<float>(sc.r) / 255.0f;
            const float sg = static_cast<float>(sc.g) / 255.0f;
            const float sb = static_cast<float>(sc.b) / 255.0f;
            PushDisc(bx, by, dotR + 1.4f * dpi, 12, 0.04f, 0.08f, 0.12f, 0.80f);
            PushDisc(bx, by, dotR, 12, sr, sg, sb, 0.96f);
            PushDisc(bx, by, dotR * 0.44f, 10, 0.98f, 1.0f, 1.0f, 0.96f);
        } else {
            // Downed teammate: pulsing crimson halo + crisp white-red rescue cross!
            const float crossHalf = (clamped ? 3.8f : 4.6f) * scale * dpi;
            const float crossThick = (std::max)(1.4f, 1.6f * scale * dpi);
            PushDisc(bx, by, crossHalf * (1.25f + 0.35f * downPulse), 12, 1.0f, 0.16f, 0.14f, 0.34f * downPulse);
            PushDisc(bx, by, crossHalf + 1.2f * dpi, 12, 0.14f, 0.02f, 0.02f, 0.84f);
            PushLine(bx - crossHalf, by, bx + crossHalf, by, crossThick, 1.0f, 0.32f, 0.28f, 0.96f);
            PushLine(bx, by - crossHalf, bx, by + crossHalf, crossThick, 1.0f, 0.32f, 0.28f, 0.96f);
        }
    }

    // 2c-bis. Live Nearby Grenades / Explosives pulsing hazard dots on radar
    if (IsGrenadeWarnEnabled()) {
        const float grenPulse = 0.50f + 0.50f * std::sin(static_cast<float>(now) * 14.0f);
        for (const auto& g : tracker.GetGrenades()) {
            if (!g.armed || g.isPreview) continue;
            float dx = g.worldPos[0] - hud.viewOrg[0];
            float dy = g.worldPos[1] - hud.viewOrg[1];
            float rx = 0.0f, ry = 0.0f;
            WorldDeltaToRadar(dx, dy, yawRad, rangeUnits, rx, ry);
            float len = std::hypot(rx, ry);
            if (len > 0.90f) {
                rx = rx / len * 0.90f;
                ry = ry / len * 0.90f;
            }
            float gx = cx + rx * radius;
            float gy = cy - ry * radius;
            float gsz = 3.8f * scale * dpi;
            PushDisc(gx, gy, gsz * (1.4f + 0.55f * grenPulse), 10, 1.0f, 0.22f, 0.14f, 0.42f * grenPulse);
            PushDiamond(gx, gy, gsz + 1.0f * dpi, 0.12f, 0.02f, 0.02f, 0.85f);
            PushDiamond(gx, gy, gsz, 1.0f, 0.45f + 0.45f * grenPulse, 0.16f, 0.98f);
        }
    }

    // 2d. Center Local Player White Arrow / Dot (always pointing straight UP)
    float pSz = 4.2f * scale * dpi;
    PushDisc(cx, cy, pSz + 1.2f * dpi, 12, 0.02f, 0.04f, 0.06f, 0.78f);
    PushDisc(cx, cy, pSz * 0.75f, 12, 1.0f, 1.0f, 1.0f, 0.98f);
    PushTri(cx, cy - pSz * 1.55f, cx - pSz * 0.7f, cy - pSz * 0.45f, cx + pSz * 0.7f, cy - pSz * 0.45f,
            1.0f, 0.62f, 0.14f, 0.95f);

    if (!verts_.empty()) {
        gl_.UseProgram(geomProg_);
        gl_.Uniform2f(locGeomViewport_, static_cast<float>(viewportWidth), static_cast<float>(viewportHeight));
        gl_.BindVertexArray(geomVao_);
        gl_.BindBuffer(gl::kArrayBuffer, geomVbo_);
        gl_.BufferData(gl::kArrayBuffer,
                       static_cast<gl::GLsizeiptr>(verts_.size() * sizeof(GeomVert)),
                       verts_.data(),
                       gl::kDynamicDraw);
        glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(verts_.size()));
    }
}

} // namespace sdiv
