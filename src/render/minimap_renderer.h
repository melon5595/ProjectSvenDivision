#pragma once

#include "render/gl_api.h"

#include <array>
#include <vector>

namespace sdiv {

// OpenGL 3.3 Core Division 2 Circular Tactical Radar Minimap + 48-Ray Real-Time LiDAR Wall Sonar
class MinimapRenderer {
public:
    MinimapRenderer() = default;
    ~MinimapRenderer();

    bool Initialize();
    void Shutdown();
    bool IsReady() const { return ready_; }

    void Reset();
    void Render(int viewportWidth, int viewportHeight);

private:
    struct GeomVert {
        float x, y;
        float r, g, b, a;
    };

    bool CreateShaders();
    void SampleLidarWalls(double now, float dt);
    void UpdateThreatSectors(double now, float dt);

    void PushTri(float x0, float y0, float x1, float y1, float x2, float y2,
                 float r, float g, float b, float a);
    void PushLine(float x0, float y0, float x1, float y1, float halfThick,
                  float r, float g, float b, float a);
    void PushDisc(float cx, float cy, float radius, int segs,
                  float r, float g, float b, float a);
    void PushDiamond(float cx, float cy, float halfSize,
                     float r, float g, float b, float a);

    static constexpr int kLidarRays = 48;

    gl::Api gl_{};
    bool ready_ = false;

    // Pass 1: SDF circular radar disc + rotating 8-sector red threat wedges + bezel + FOV cone
    GLuint discProg_ = 0;
    GLuint discVao_ = 0;
    GLuint discVbo_ = 0;
    GLint locDiscViewport_ = -1;
    GLint locDiscCenter_ = -1;
    GLint locDiscRadius_ = -1;
    GLint locDiscYawRad_ = -1;
    GLint locDiscConflict_ = -1;
    GLint locDiscTime_ = -1;
    GLint locDiscSectors_ = -1;

    // Pass 2: 2D LiDAR floor/wall segments + teammate/rogue/boss blips + player chevron
    GLuint geomProg_ = 0;
    GLuint geomVao_ = 0;
    GLuint geomVbo_ = 0;
    GLint locGeomViewport_ = -1;
    std::vector<GeomVert> verts_;

    // Smoothed 48-ray world-space LiDAR hits (angle k * 7.5 deg)
    std::array<float, kLidarRays> lidarTarget_{};
    std::array<float, kLidarRays> lidarSmooth_{};
    std::array<bool, kLidarRays> lidarHit_{};
    int lidarCursor_ = 0;
    float lastRangeUnits_ = 1600.0f;
    double lastLidarTraceAt_ = -10.0;

    // Smooth 8 player-relative threat sector intensities (0 = ahead, clockwise/CCW 45 deg each)
    std::array<float, 8> sectorAlpha_{};
    float conflictBlend_ = 0.0f;
};

} // namespace sdiv
