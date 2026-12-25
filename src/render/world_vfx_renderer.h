#pragma once

struct model_s;

namespace sdiv {

// Pure client-side 3D world-space tactical VFX rendered inside HUD_DrawTransparentTriangles
// via HLSDK pTriAPI (native Z-buffer occlusion in BOTH MetaHookSv Renderer.dll and vanilla hw.dll!):
//   1. Division 2 Downed Teammate Ground Ring + Medkit 3.0s Green Revive Progress Arc
//   2. Division 2 Color-Coded 3D Loot Pillars (Weapons / Heavy / Medkit / Armor / Ammo)
class WorldVfxRenderer {
public:
    static WorldVfxRenderer& Instance();

    void OnVidInit();
    void Shutdown();
    void Render();

private:
    WorldVfxRenderer() = default;

    bool EnsureSpritesLoaded();
    void RenderReviveRings(double now, const float camPos[3]);
    void RenderLootPillars(double now, const float camPos[3]);

    struct model_s* whiteSprite_ = nullptr;
    bool triedLoad_ = false;
};

} // namespace sdiv
