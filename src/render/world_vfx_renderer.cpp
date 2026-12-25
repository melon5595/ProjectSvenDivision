#include "render/world_vfx_renderer.h"
#include "core/cvars.h"
#include "core/plugin.h"
#include "data/hud_state.h"
#include "data/usermsg_hook.h"
#include "data/world_tracker.h"

#include <com_model.h>
#include <triangleapi.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace sdiv {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;
constexpr float kUnitsPerMeter = 39.37f;

inline float ClampColor(float v) {
    return std::clamp(v, 0.0f, 0.995f);
}

// Flat horizontal circular arc/ring in XY plane at z = cz
void DrawFlatRingArc(triangleapi_t* tri, float cx, float cy, float cz,
                     float rInner, float rOuter,
                     float startAngle, float sweepAngle, int segments,
                     float r, float g, float b, float aInner, float aOuter,
                     int renderMode) {
    if (!tri || segments < 2 || sweepAngle <= 0.001f) return;
    tri->RenderMode(renderMode);
    tri->Begin(TRI_QUAD_STRIP);
    for (int i = 0; i <= segments; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(segments);
        const float ang = startAngle + sweepAngle * t;
        const float cs = std::cos(ang);
        const float sn = std::sin(ang);

        tri->Color4f(ClampColor(r), ClampColor(g), ClampColor(b), ClampColor(aInner));
        tri->TexCoord2f(t, 0.0f);
        tri->Vertex3f(cx + cs * rInner, cy + sn * rInner, cz);

        tri->Color4f(ClampColor(r), ClampColor(g), ClampColor(b), ClampColor(aOuter));
        tri->TexCoord2f(t, 1.0f);
        tri->Vertex3f(cx + cs * rOuter, cy + sn * rOuter, cz);
    }
    tri->End();
}

// Vertical cylindrical holographic light curtain rising from zBase to zBase + height along an arc
void DrawArcCurtain(triangleapi_t* tri, float cx, float cy, float zBase,
                    float radius, float height,
                    float startAngle, float sweepAngle, int segments,
                    float r, float g, float b, float aBottom, float aTop) {
    if (!tri || segments < 2 || sweepAngle <= 0.001f || height <= 0.5f) return;
    tri->RenderMode(kRenderTransAdd);
    tri->Begin(TRI_QUAD_STRIP);
    for (int i = 0; i <= segments; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(segments);
        const float ang = startAngle + sweepAngle * t;
        const float cs = std::cos(ang);
        const float sn = std::sin(ang);
        const float vx = cx + cs * radius;
        const float vy = cy + sn * radius;

        tri->Color4f(ClampColor(r), ClampColor(g), ClampColor(b), ClampColor(aBottom));
        tri->TexCoord2f(t, 0.0f);
        tri->Vertex3f(vx, vy, zBase);

        tri->Color4f(ClampColor(r), ClampColor(g), ClampColor(b), ClampColor(aTop));
        tri->TexCoord2f(t, 1.0f);
        tri->Vertex3f(vx, vy, zBase + height);
    }
    tri->End();
}

// Flat horizontal filled disc on the floor
void DrawFloorDisc(triangleapi_t* tri, float cx, float cy, float cz,
                   float radius, int segments,
                   float r, float g, float b, float centerAlpha, float edgeAlpha,
                   int renderMode) {
    if (!tri || segments < 6 || (centerAlpha <= 0.003f && edgeAlpha <= 0.003f)) return;
    tri->RenderMode(renderMode);
    tri->Begin(TRI_TRIANGLE_FAN);
    tri->Color4f(ClampColor(r), ClampColor(g), ClampColor(b), ClampColor(centerAlpha));
    tri->TexCoord2f(0.5f, 0.5f);
    tri->Vertex3f(cx, cy, cz);

    for (int i = 0; i <= segments; ++i) {
        const float ang = kTwoPi * (static_cast<float>(i) / static_cast<float>(segments));
        tri->Color4f(ClampColor(r), ClampColor(g), ClampColor(b), ClampColor(edgeAlpha));
        tri->TexCoord2f(0.5f, 0.5f);
        tri->Vertex3f(cx + std::cos(ang) * radius, cy + std::sin(ang) * radius, cz);
    }
    tri->End();
}

// Broad flat-shouldered 6-strip cylindrical volumetric profile!
// Lateral profile: [-1.0: 0.0] -> [-0.76: 0.72] -> [-0.48: 0.92] -> [0.0: 1.0] -> [+0.48: 0.92] -> [+0.76: 0.72] -> [+1.0: 0.0]
// Delivers full thick Division 2 cylindrical light volume across 76% of the width + soft feathered edges!
void DrawFeatheredVolumetricColumn(triangleapi_t* tri,
                                   float cx, float cy, float z0, float z1,
                                   float rx, float ry,
                                   float halfW0, float halfW1,
                                   float r, float g, float b,
                                   float aBot, float aTop) {
    if (aBot <= 0.004f && aTop <= 0.004f) return;
    static constexpr float kPos[7] = {-1.0f, -0.76f, -0.48f, 0.0f, 0.48f, 0.76f, 1.0f};
    static constexpr float kFac[7] = {0.0f, 0.72f, 0.92f, 1.0f, 0.92f, 0.72f, 0.0f};

    tri->Begin(TRI_QUADS);
    for (int i = 0; i < 6; ++i) {
        const float l0 = kPos[i] * halfW0;
        const float r0 = kPos[i + 1] * halfW0;
        const float l1 = kPos[i] * halfW1;
        const float r1 = kPos[i + 1] * halfW1;

        const float abL = aBot * kFac[i];
        const float abR = aBot * kFac[i + 1];
        const float atL = aTop * kFac[i];
        const float atR = aTop * kFac[i + 1];

        tri->Color4f(ClampColor(r), ClampColor(g), ClampColor(b), ClampColor(abL));
        tri->TexCoord2f(0.0f, 0.0f);
        tri->Vertex3f(cx + rx * l0, cy + ry * l0, z0);

        tri->Color4f(ClampColor(r), ClampColor(g), ClampColor(b), ClampColor(abR));
        tri->TexCoord2f(1.0f, 0.0f);
        tri->Vertex3f(cx + rx * r0, cy + ry * r0, z0);

        tri->Color4f(ClampColor(r), ClampColor(g), ClampColor(b), ClampColor(atR));
        tri->TexCoord2f(1.0f, 1.0f);
        tri->Vertex3f(cx + rx * r1, cy + ry * r1, z1);

        tri->Color4f(ClampColor(r), ClampColor(g), ClampColor(b), ClampColor(atL));
        tri->TexCoord2f(0.0f, 1.0f);
        tri->Vertex3f(cx + rx * l1, cy + ry * l1, z1);
    }
    tri->End();
}

// Soft vertical filament streak (feathered horizontally & vertically)
void DrawVerticalFilament(triangleapi_t* tri,
                          float cx, float cy, float z0, float z1,
                          float rx, float ry,
                          float offset, float halfW,
                          float r, float g, float b,
                          float aBot, float aTop) {
    if (aBot <= 0.005f && aTop <= 0.005f) return;
    const float fx = cx + rx * offset;
    const float fy = cy + ry * offset;
    tri->Begin(TRI_QUADS);
    // Left fade
    tri->Color4f(ClampColor(r), ClampColor(g), ClampColor(b), 0.0f);
    tri->TexCoord2f(0.0f, 0.0f);
    tri->Vertex3f(fx - rx * halfW, fy - ry * halfW, z0);
    tri->Color4f(ClampColor(r), ClampColor(g), ClampColor(b), ClampColor(aBot));
    tri->TexCoord2f(0.5f, 0.0f);
    tri->Vertex3f(fx, fy, z0);
    tri->Color4f(ClampColor(r), ClampColor(g), ClampColor(b), ClampColor(aTop));
    tri->TexCoord2f(0.5f, 1.0f);
    tri->Vertex3f(fx, fy, z1);
    tri->Color4f(ClampColor(r), ClampColor(g), ClampColor(b), 0.0f);
    tri->TexCoord2f(0.0f, 1.0f);
    tri->Vertex3f(fx - rx * halfW, fy - ry * halfW, z1);

    // Right fade
    tri->Color4f(ClampColor(r), ClampColor(g), ClampColor(b), ClampColor(aBot));
    tri->TexCoord2f(0.5f, 0.0f);
    tri->Vertex3f(fx, fy, z0);
    tri->Color4f(ClampColor(r), ClampColor(g), ClampColor(b), 0.0f);
    tri->TexCoord2f(1.0f, 0.0f);
    tri->Vertex3f(fx + rx * halfW, fy + ry * halfW, z0);
    tri->Color4f(ClampColor(r), ClampColor(g), ClampColor(b), 0.0f);
    tri->TexCoord2f(1.0f, 1.0f);
    tri->Vertex3f(fx + rx * halfW, fy + ry * halfW, z1);
    tri->Color4f(ClampColor(r), ClampColor(g), ClampColor(b), ClampColor(aTop));
    tri->TexCoord2f(0.5f, 1.0f);
    tri->Vertex3f(fx, fy, z1);
    tri->End();
}

// Billboarded diamond particle (exact match to Division 2 rising floating diamonds!)
void DrawBillboardDiamond(triangleapi_t* tri,
                          float cx, float cy, float cz,
                          float rx, float ry,
                          float radius,
                          float r, float g, float b, float a) {
    if (a <= 0.02f) return;
    tri->Begin(TRI_QUADS);
    tri->Color4f(ClampColor(r), ClampColor(g), ClampColor(b), ClampColor(a));
    tri->TexCoord2f(0.5f, 0.0f);
    tri->Vertex3f(cx, cy, cz + radius);
    tri->TexCoord2f(1.0f, 0.5f);
    tri->Vertex3f(cx + rx * radius, cy + ry * radius, cz);
    tri->TexCoord2f(0.5f, 1.0f);
    tri->Vertex3f(cx, cy, cz - radius);
    tri->TexCoord2f(0.0f, 0.5f);
    tri->Vertex3f(cx - rx * radius, cy - ry * radius, cz);
    tri->End();
}

// Soft glowing upward chevron (Division 2 signature rising arrow inside Weapon/Exotic beams!)
void DrawUpwardChevron(triangleapi_t* tri,
                       float cx, float cy, float cz,
                       float rx, float ry,
                       float halfW, float thickZ, float riseZ,
                       float r, float g, float b, float a) {
    if (a <= 0.02f) return;
    tri->Begin(TRI_QUADS);
    tri->Color4f(ClampColor(r), ClampColor(g), ClampColor(b), 0.0f);
    tri->TexCoord2f(0.0f, 0.0f);
    tri->Vertex3f(cx - rx * halfW, cy - ry * halfW, cz);
    tri->Color4f(ClampColor(r), ClampColor(g), ClampColor(b), ClampColor(a));
    tri->TexCoord2f(0.5f, 0.0f);
    tri->Vertex3f(cx, cy, cz + riseZ);
    tri->Color4f(ClampColor(r), ClampColor(g), ClampColor(b), ClampColor(a));
    tri->TexCoord2f(0.5f, 1.0f);
    tri->Vertex3f(cx, cy, cz + riseZ + thickZ);
    tri->Color4f(ClampColor(r), ClampColor(g), ClampColor(b), 0.0f);
    tri->TexCoord2f(0.0f, 1.0f);
    tri->Vertex3f(cx - rx * halfW, cy - ry * halfW, cz + thickZ);

    tri->Color4f(ClampColor(r), ClampColor(g), ClampColor(b), ClampColor(a));
    tri->TexCoord2f(0.5f, 0.0f);
    tri->Vertex3f(cx, cy, cz + riseZ);
    tri->Color4f(ClampColor(r), ClampColor(g), ClampColor(b), 0.0f);
    tri->TexCoord2f(1.0f, 0.0f);
    tri->Vertex3f(cx + rx * halfW, cy + ry * halfW, cz);
    tri->Color4f(ClampColor(r), ClampColor(g), ClampColor(b), 0.0f);
    tri->TexCoord2f(1.0f, 1.0f);
    tri->Vertex3f(cx + rx * halfW, cy + ry * halfW, cz + thickZ);
    tri->Color4f(ClampColor(r), ClampColor(g), ClampColor(b), ClampColor(a));
    tri->TexCoord2f(0.5f, 1.0f);
    tri->Vertex3f(cx, cy, cz + riseZ + thickZ);
    tri->End();
}

struct LootVisualSpec {
    float r, g, b;         // Primary rich saturated color
    float hotR, hotG, hotB;// Blazing white-hot center emitter color (like real Division 2 HDR!)
    float height;          // Tall vertical beam height (units)
    float halfWidth;       // Feathered volumetric shaft half-width (units)
    float groundRadius;    // Glowing floor disc radius (units)
    float baseAlpha;
    bool hasChevron;
};

LootVisualSpec GetLootVisualSpec(LootKind kind) {
    switch (kind) {
        case LootKind::HeavyWeapon: // Division 2 Exotic Coral-Red
            return {1.00f, 0.27f, 0.20f, 1.00f, 0.74f, 0.62f, 320.0f, 17.5f, 24.0f, 0.94f, true};
        case LootKind::Weapon:      // Division 2 High-End Solar Gold (matches Screenshot 1!)
            return {1.00f, 0.68f, 0.08f, 1.00f, 0.94f, 0.56f, 285.0f, 15.5f, 21.5f, 0.92f, true};
        case LootKind::Medkit:      // Division 2 Gear-Set Neon Emerald
            return {0.14f, 0.96f, 0.52f, 0.68f, 1.00f, 0.84f, 230.0f, 13.5f, 18.5f, 0.88f, false};
        case LootKind::Armor:       // Division 2 Tactical Electric Cyan
            return {0.18f, 0.78f, 1.00f, 0.74f, 0.96f, 1.00f, 220.0f, 13.5f, 18.5f, 0.88f, false};
        case LootKind::Ammo:        // Tactical Silver-White (crisp, clean, subtle height)
        default:
            return {0.82f, 0.87f, 0.94f, 0.98f, 0.99f, 1.00f, 150.0f, 10.5f, 14.0f, 0.76f, false};
    }
}

} // namespace

WorldVfxRenderer& WorldVfxRenderer::Instance() {
    static WorldVfxRenderer instance;
    return instance;
}

void WorldVfxRenderer::OnVidInit() {
    whiteSprite_ = nullptr;
    triedLoad_ = false;
}

void WorldVfxRenderer::Shutdown() {
    whiteSprite_ = nullptr;
    triedLoad_ = false;
}

bool WorldVfxRenderer::EnsureSpritesLoaded() {
    if (whiteSprite_) return true;
    if (triedLoad_) return false;
    triedLoad_ = true;

    if (!g_engfuncs.pfnSPR_Load || !g_engfuncs.GetSpritePointer) {
        return false;
    }
    auto hWhite = g_engfuncs.pfnSPR_Load("sprites/white.spr");
    if (hWhite) {
        whiteSprite_ = const_cast<model_s*>(g_engfuncs.GetSpritePointer(hWhite));
    }
    if (!whiteSprite_) {
        auto hFallback = g_engfuncs.pfnSPR_Load("sprites/laserbeam.spr");
        if (hFallback) {
            whiteSprite_ = const_cast<model_s*>(g_engfuncs.GetSpritePointer(hFallback));
        }
    }
    return whiteSprite_ != nullptr;
}

void WorldVfxRenderer::Render() {
    if (!IsPluginEnabled()) return;
    const bool drawRings = IsReviveRingEnabled();
    const bool drawLoot = IsLootBeamsEnabled();
    if (!drawRings && !drawLoot) return;

    const auto& hud = GetHudState();
    if (!hud.inGame || hud.intermission) return;

    const auto& tracker = WorldTracker::Instance();
    const bool hasRings = drawRings && !tracker.GetDownedRings().empty();
    const bool hasLoot = drawLoot && !tracker.GetLootItems().empty();
    if (!hasRings && !hasLoot) return;

    triangleapi_t* tri = g_engfuncs.pTriAPI;
    if (!tri || !tri->Begin || !tri->End || !tri->SpriteTexture) return;
    if (!EnsureSpritesLoaded()) return;

    if (!tri->SpriteTexture(whiteSprite_, 0)) {
        return;
    }
    tri->CullFace(TRI_NONE);

    if (hasRings) {
        RenderReviveRings(hud.elapsedTime, hud.viewOrg);
    }
    if (hasLoot) {
        RenderLootPillars(hud.elapsedTime, hud.viewOrg);
    }

    tri->RenderMode(kRenderNormal);
    tri->CullFace(TRI_FRONT);
}

void WorldVfxRenderer::RenderReviveRings(double now, const float camPos[3]) {
    triangleapi_t* tri = g_engfuncs.pTriAPI;
    const auto& rings = WorldTracker::Instance().GetDownedRings();

    for (const auto& ring : rings) {
        if (!ring.active) continue;

        const float dx = ring.worldPos[0] - camPos[0];
        const float dy = ring.worldPos[1] - camPos[1];
        const float dz = ring.worldPos[2] - camPos[2];
        const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (dist > 2600.0f) continue;

        const float distFade = (dist > 2000.0f) ? std::clamp((2600.0f - dist) / 600.0f, 0.0f, 1.0f) : 1.0f;
        const float cx = ring.worldPos[0];
        const float cy = ring.worldPos[1];
        const float cz = ring.floorZ + 2.2f;

        if (ring.reviveBurst) {
            const float bt = std::clamp(static_cast<float>((now - ring.reviveBurstAt) / 0.65), 0.0f, 1.0f);
            const float ease = 1.0f - (1.0f - bt) * (1.0f - bt);
            const float fade = (1.0f - bt) * distFade;
            const float rExp = 28.0f + ease * 26.0f;

            DrawFlatRingArc(tri, cx, cy, cz + ease * 4.0f,
                            rExp - 4.5f, rExp + 1.5f, 0.0f, kTwoPi, 44,
                            0.28f, 0.99f, 0.45f, 0.90f * fade, 0.45f * fade, kRenderTransAdd);
            DrawArcCurtain(tri, cx, cy, cz, rExp, 28.0f * (1.0f - bt * 0.4f),
                           0.0f, kTwoPi, 36,
                           0.25f, 0.98f, 0.48f, 0.55f * fade, 0.0f);
            continue;
        }

        const float pulse = 0.78f + 0.22f * std::sin(static_cast<float>(now) * 3.8f);
        const float startAng = kPi * 0.5f;

        DrawFlatRingArc(tri, cx, cy, cz - 0.2f,
                        21.5f, 30.8f, 0.0f, kTwoPi, 44,
                        0.04f, 0.05f, 0.06f, 0.50f * distFade, 0.50f * distFade, kRenderTransAlpha);

        DrawFlatRingArc(tri, cx, cy, cz,
                        22.8f, 26.4f, 0.0f, kTwoPi, 44,
                        0.92f, 0.17f, 0.14f, 0.86f * pulse * distFade, 0.90f * pulse * distFade, kRenderTransAlpha);
        DrawFlatRingArc(tri, cx, cy, cz + 0.15f,
                        23.4f, 25.8f, 0.0f, kTwoPi, 44,
                        0.98f, 0.26f, 0.18f, 0.45f * pulse * distFade, 0.45f * pulse * distFade, kRenderTransAdd);

        DrawArcCurtain(tri, cx, cy, cz, 24.6f, 11.0f, 0.0f, kTwoPi, 32,
                       0.95f, 0.20f, 0.16f, 0.26f * pulse * distFade, 0.0f);

        DrawFlatRingArc(tri, cx, cy, cz + 0.1f,
                        35.0f, 35.85f, 0.0f, kTwoPi, 48,
                        0.92f, 0.94f, 0.96f, 0.30f * distFade, 0.30f * distFade, kRenderTransAdd);
        for (int k = 0; k < 4; ++k) {
            const float a = static_cast<float>(k) * (kPi * 0.5f) + static_cast<float>(now) * 0.22f;
            DrawFlatRingArc(tri, cx, cy, cz + 0.15f,
                            33.2f, 37.6f, a - 0.03f, 0.06f, 2,
                            1.0f, 0.56f, 0.16f, 0.56f * distFade, 0.56f * distFade, kRenderTransAdd);
        }

        if (ring.reviveProgress > 0.004f) {
            const float p = std::clamp(ring.reviveProgress, 0.0f, 1.0f);
            const float sweep = kTwoPi * p;
            const int segs = (std::max)(6, static_cast<int>(std::ceil(p * 48.0f)));

            DrawFlatRingArc(tri, cx, cy, cz + 0.25f,
                            26.8f, 30.8f, startAng, sweep, segs,
                            0.24f, 0.98f, 0.40f, 0.94f * distFade, 0.96f * distFade, kRenderTransAlpha);
            DrawFlatRingArc(tri, cx, cy, cz + 0.35f,
                            26.4f, 31.4f, startAng, sweep, segs,
                            0.36f, 0.99f, 0.50f, 0.58f * distFade, 0.42f * distFade, kRenderTransAdd);
            DrawArcCurtain(tri, cx, cy, cz + 0.25f, 29.0f, 18.0f + 10.0f * p,
                           startAng, sweep, segs,
                           0.28f, 0.99f, 0.48f, 0.46f * distFade, 0.0f);

            const float tipAng = startAng + sweep;
            DrawFlatRingArc(tri, cx, cy, cz + 0.45f,
                            25.5f, 32.5f, tipAng - 0.06f, 0.12f, 3,
                            0.85f, 0.99f, 0.88f, 0.94f * distFade, 0.94f * distFade, kRenderTransAdd);
        }
    }
}

void WorldVfxRenderer::RenderLootPillars(double now, const float camPos[3]) {
    triangleapi_t* tri = g_engfuncs.pTriAPI;
    const auto& items = WorldTracker::Instance().GetLootItems();
    const float maxRangeUnits = GetLootBeamRangeMeters() * kUnitsPerMeter;
    const float alphaScale = GetLootBeamAlpha();
    const float widthScale = GetLootBeamWidth();

    struct DrawCandidate {
        const TrackedLootItem* item;
        float distSq;
        float dist;
    };
    std::vector<DrawCandidate> visible;
    visible.reserve(items.size());

    const float maxDistSq = maxRangeUnits * maxRangeUnits;
    for (const auto& item : items) {
        if (!item.isPreview && item.kind == LootKind::Ammo && !IsLootAmmoEnabled()) {
            continue;
        }
        const float dx = item.worldPos[0] - camPos[0];
        const float dy = item.worldPos[1] - camPos[1];
        const float dz = item.worldPos[2] - camPos[2];
        const float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 > maxDistSq || d2 < 25.0f) continue;
        visible.push_back({&item, d2, std::sqrt(d2)});
    }
    if (visible.empty()) return;

    if (visible.size() > 24) {
        std::nth_element(visible.begin(), visible.begin() + 24, visible.end(),
                         [](const DrawCandidate& a, const DrawCandidate& b) { return a.distSq < b.distSq; });
        visible.resize(24);
    }

    std::sort(visible.begin(), visible.end(),
              [](const DrawCandidate& a, const DrawCandidate& b) { return a.distSq > b.distSq; });

    for (const auto& cand : visible) {
        const auto& item = *cand.item;
        const float dist = cand.dist;
        const float distMeters = dist / kUnitsPerMeter;
        const auto spec = GetLootVisualSpec(item.kind);

        float distFade = 1.0f;
        const float fadeStart = maxRangeUnits * 0.75f;
        if (dist > fadeStart) {
            distFade = std::clamp((maxRangeUnits - dist) / (std::max)(1.0f, maxRangeUnits - fadeStart), 0.0f, 1.0f);
        }

        // Smooth Far <-> Close Morph (Far > 5.8m: towering radiant beacon | Close < 2.4m: sleek focused beam + diamonds)
        const float closeT = std::clamp((5.8f - distMeters) / 3.4f, 0.0f, 1.0f);
        const float farT = 1.0f - closeT;

        const float pulse = 0.94f + 0.06f * std::sin(static_cast<float>(now) * 2.4f + static_cast<float>(item.entIndex) * 1.37f);
        const float aBase = std::clamp(spec.baseAlpha * alphaScale * distFade * pulse, 0.0f, 0.99f);
        if (aBase <= 0.02f) continue;

        const float cx = item.worldPos[0];
        const float cy = item.worldPos[1];
        const float cz = item.floorZ + 1.3f;

        float toCamX = camPos[0] - cx;
        float toCamY = camPos[1] - cy;
        float horizLen = std::hypot(toCamX, toCamY);
        float rx = 1.0f;
        float ry = 0.0f;
        if (horizLen > 0.001f) {
            rx = -toCamY / horizLen;
            ry = toCamX / horizLen;
        }

        const float hw = spec.halfWidth * widthScale * (1.0f - closeT * 0.24f);
        const float pillarH = spec.height * (0.88f + 0.12f * farT);
        const float gRad = spec.groundRadius * (0.90f + 0.10f * widthScale);

        const float zRoot = cz + 6.5f;             // Smooth bottom blend-in (ZERO hard flat cut across floor disc!)
        const float zFlare = cz + 46.0f;           // Intense lower light pool flare (exact match to Screenshot 1!)
        const float zMid = cz + pillarH * 0.48f;
        const float zTop = cz + pillarH;

        // =====================================================================
        // LAYER 1: Multi-Layer Luminous Ground Projection Disc
        //   - Soft glowing floor pad + bright crisp perimeter rim + center flare
        // =====================================================================
        DrawFloorDisc(tri, cx, cy, cz, gRad * 1.04f, 32,
                      spec.r, spec.g, spec.b, aBase * 0.48f, aBase * 0.14f, kRenderTransAlpha);
        DrawFloorDisc(tri, cx, cy, cz + 0.06f, gRad * 0.88f, 32,
                      spec.hotR, spec.hotG, spec.hotB, aBase * 0.62f, aBase * 0.16f, kRenderTransAdd);
        DrawFloorDisc(tri, cx, cy, cz + 0.10f, gRad * 0.42f, 24,
                      spec.hotR, spec.hotG, spec.hotB, aBase * 0.82f, 0.0f, kRenderTransAdd);

        // Crisp double glowing perimeter ring
        DrawFlatRingArc(tri, cx, cy, cz + 0.14f,
                        gRad * 0.92f, gRad * 1.01f, 0.0f, kTwoPi, 36,
                        spec.hotR, spec.hotG, spec.hotB, aBase * 0.90f, aBase * 0.55f, kRenderTransAlpha);
        DrawFlatRingArc(tri, cx, cy, cz + 0.18f,
                        gRad * 0.90f, gRad * 1.06f, 0.0f, kTwoPi, 36,
                        spec.r, spec.g, spec.b, aBase * 0.65f, 0.0f, kRenderTransAdd);

        // Subtle expanding concentric sonar ring on floor
        {
            const float rp = static_cast<float>(std::fmod(now * 0.46 + static_cast<double>(std::abs(item.entIndex)) * 0.23, 1.0));
            const float pr = gRad * (0.26f + rp * 0.92f);
            const float pa = (1.0f - rp) * aBase * 0.46f;
            DrawFlatRingArc(tri, cx, cy, cz + 0.22f,
                            pr - 0.8f, pr + 0.3f, 0.0f, kTwoPi, 28,
                            spec.hotR, spec.hotG, spec.hotB, pa, pa * 0.2f, kRenderTransAdd);
        }

        // =====================================================================
        // LAYER 2: Feathered Saturated Alpha Body (ZERO hard rectangular edges!)
        //   Fades smoothly 0 -> center -> 0 horizontally AND blends into floor disc!
        // =====================================================================
        tri->RenderMode(kRenderTransAlpha);
        DrawFeatheredVolumetricColumn(tri, cx, cy, cz, zRoot, rx, ry,
                                      hw * 1.15f, hw * 1.08f,
                                      spec.r, spec.g, spec.b, aBase * 0.12f, aBase * 0.54f);
        DrawFeatheredVolumetricColumn(tri, cx, cy, zRoot, zFlare, rx, ry,
                                      hw * 1.08f, hw * 0.96f,
                                      spec.r, spec.g, spec.b, aBase * 0.54f, aBase * 0.42f);
        DrawFeatheredVolumetricColumn(tri, cx, cy, zFlare, zMid, rx, ry,
                                      hw * 0.96f, hw * 0.90f,
                                      spec.r, spec.g, spec.b, aBase * 0.42f, aBase * 0.26f);
        DrawFeatheredVolumetricColumn(tri, cx, cy, zMid, zTop, rx, ry,
                                      hw * 0.90f, hw * 0.82f,
                                      spec.r, spec.g, spec.b, aBase * 0.26f, 0.0f);

        // =====================================================================
        // LAYER 3: Multi-Pass Blazing Additive Volumetric Light (Screenshot 1!)
        //   3a. Wide soft outer atmospheric scatter halo (1.85x width)
        //   3b. Saturated luminous mid-beam (1.05x width)
        //   3c. DOUBLE-STACKED blazing white-hot central emitter core (0.38x width)
        //   3d. Intense base light pool flare right above floor disc!
        // =====================================================================
        tri->RenderMode(kRenderTransAdd);

        // 3a. Wide soft outer atmospheric scatter
        DrawFeatheredVolumetricColumn(tri, cx, cy, cz, zFlare, rx, ry,
                                      hw * 1.95f, hw * 1.75f,
                                      spec.r, spec.g, spec.b, aBase * 0.46f, aBase * 0.34f);
        DrawFeatheredVolumetricColumn(tri, cx, cy, zFlare, zMid, rx, ry,
                                      hw * 1.75f, hw * 1.55f,
                                      spec.r, spec.g, spec.b, aBase * 0.34f, aBase * 0.20f);
        DrawFeatheredVolumetricColumn(tri, cx, cy, zMid, zTop, rx, ry,
                                      hw * 1.55f, hw * 1.25f,
                                      spec.r, spec.g, spec.b, aBase * 0.20f, 0.0f);

        // 3b. Saturated luminous mid-beam
        DrawFeatheredVolumetricColumn(tri, cx, cy, cz, zRoot, rx, ry,
                                      hw * 1.10f, hw * 1.05f,
                                      spec.r, spec.g, spec.b, aBase * 0.30f, aBase * 0.82f);
        DrawFeatheredVolumetricColumn(tri, cx, cy, zRoot, zFlare, rx, ry,
                                      hw * 1.05f, hw * 0.92f,
                                      spec.r, spec.g, spec.b, aBase * 0.82f, aBase * 0.62f);
        DrawFeatheredVolumetricColumn(tri, cx, cy, zFlare, zMid, rx, ry,
                                      hw * 0.92f, hw * 0.82f,
                                      spec.r, spec.g, spec.b, aBase * 0.62f, aBase * 0.36f);
        DrawFeatheredVolumetricColumn(tri, cx, cy, zMid, zTop, rx, ry,
                                      hw * 0.82f, hw * 0.68f,
                                      spec.r, spec.g, spec.b, aBase * 0.36f, 0.0f);

        // 3c. TRIPLE-STACKED Blazing Cylindrical Core (intense high-luminance center spine!)
        for (int pass = 0; pass < 3; ++pass) {
            const float coreW = (pass == 0) ? (hw * 0.72f) : ((pass == 1) ? (hw * 0.42f) : (hw * 0.22f));
            const float cr = (pass == 0) ? spec.hotR : ((pass == 1) ? ClampColor(spec.hotR * 0.50f + 0.50f) : ClampColor(spec.hotR * 0.28f + 0.72f));
            const float cg = (pass == 0) ? spec.hotG : ((pass == 1) ? ClampColor(spec.hotG * 0.50f + 0.50f) : ClampColor(spec.hotG * 0.28f + 0.72f));
            const float cb = (pass == 0) ? spec.hotB : ((pass == 1) ? ClampColor(spec.hotB * 0.50f + 0.50f) : ClampColor(spec.hotB * 0.28f + 0.72f));
            const float ca = (pass == 0) ? (aBase * 0.94f) : ((pass == 1) ? (aBase * 0.86f) : (aBase * 0.96f));

            DrawFeatheredVolumetricColumn(tri, cx, cy, cz, zRoot, rx, ry,
                                          coreW * 1.18f, coreW,
                                          cr, cg, cb, ca * 0.72f, ca);
            DrawFeatheredVolumetricColumn(tri, cx, cy, zRoot, zFlare, rx, ry,
                                          coreW, coreW * 0.90f,
                                          cr, cg, cb, ca, ca * 0.84f);
            DrawFeatheredVolumetricColumn(tri, cx, cy, zFlare, zMid, rx, ry,
                                          coreW * 0.90f, coreW * 0.76f,
                                          cr, cg, cb, ca * 0.84f, ca * 0.54f);
            DrawFeatheredVolumetricColumn(tri, cx, cy, zMid, cz + pillarH * 0.96f, rx, ry,
                                          coreW * 0.76f, coreW * 0.48f,
                                          cr, cg, cb, ca * 0.54f, 0.0f);
        }

        // 3d. True 3D Hollow Cylindrical Light Shell (creates real 3D parallax & edge rim volume!)
        DrawArcCurtain(tri, cx, cy, zRoot, hw * 0.66f, pillarH * 0.65f, 0.0f, kTwoPi, 24,
                       spec.r, spec.g, spec.b, aBase * 0.34f, 0.0f);

        // 3e. Soft vertical optical side filaments (delicate holographic sheen)
        for (int side = -1; side <= 1; side += 2) {
            const float s = static_cast<float>(side);
            DrawVerticalFilament(tri, cx, cy, zRoot, cz + pillarH * 0.80f, rx, ry,
                                 s * hw * 0.80f, hw * 0.18f,
                                 spec.hotR, spec.hotG, spec.hotB, aBase * 0.48f, 0.0f);
        }

        // =====================================================================
        // LAYER 4: Rising Energy Rings, Upward Chevron (▲) & Floating Diamonds (◆)
        // =====================================================================
        for (int rIdx = 0; rIdx < 2; ++rIdx) {
            const float ph = static_cast<float>(std::fmod(
                now * 0.36 + static_cast<double>(rIdx) * 0.5 + static_cast<double>(std::abs(item.entIndex)) * 0.13, 1.0));
            const float ringZ = zRoot + ph * (pillarH * 0.56f);
            const float ringFade = std::sin(ph * kPi) * aBase * 0.50f;
            if (ringFade > 0.03f) {
                const float rr = hw * (0.85f - ph * 0.12f);
                DrawFlatRingArc(tri, cx, cy, ringZ,
                                rr * 0.82f, rr, 0.0f, kTwoPi, 22,
                                spec.hotR, spec.hotG, spec.hotB, ringFade, ringFade * 0.25f, kRenderTransAdd);
            }
        }

        if (spec.hasChevron && farT > 0.15f) {
            const float chPh = static_cast<float>(std::fmod(now * 0.32 + static_cast<double>(std::abs(item.entIndex)) * 0.29, 1.0));
            const float chZ = cz + 82.0f + chPh * (pillarH * 0.44f);
            const float chFade = std::sin(chPh * kPi) * aBase * 0.85f * farT;
            tri->RenderMode(kRenderTransAdd);
            DrawUpwardChevron(tri, cx, cy, chZ, rx, ry,
                              hw * 0.78f, 7.5f, 11.0f,
                              spec.hotR, spec.hotG, spec.hotB, chFade);
        }

        // Floating rising glowing diamond sparks (◆) around the pillar
        tri->RenderMode(kRenderTransAdd);
        const int numDiamonds = (closeT > 0.25f) ? 6 : 3;
        for (int d = 0; d < numDiamonds; ++d) {
            const float ph = static_cast<float>(std::fmod(
                now * 0.30 + static_cast<double>(d) / static_cast<double>(numDiamonds) +
                static_cast<double>(std::abs(item.entIndex)) * 0.19, 1.0));
            const float dzPos = cz + 12.0f + ph * (pillarH * 0.72f);
            const float sideSign = (d % 2 == 0) ? -1.0f : 1.0f;
            const float lateral = sideSign * (hw * (0.95f + 0.35f * static_cast<float>((d * 7) % 3) * 0.5f) + 3.0f);
            const float dFade = std::sin(ph * kPi) * aBase * (0.58f + 0.42f * closeT);
            const float dRad = (1.6f + 0.7f * closeT) * ((d % 3 == 0) ? 1.25f : 0.85f);
            DrawBillboardDiamond(tri, cx + rx * lateral, cy + ry * lateral, dzPos,
                                 rx, ry, dRad, spec.hotR, spec.hotG, spec.hotB, dFade);
        }
    }
}

} // namespace sdiv
