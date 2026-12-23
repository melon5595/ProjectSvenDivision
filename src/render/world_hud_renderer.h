#pragma once

#include "render/gl_api.h"

#include <array>
#include <cstdint>
#include <vector>

namespace sdiv {

// High-FPS OpenGL 3.3 Core renderer for 3D world-projected Division 2 elements:
//   - Monster overhead health bars (replacing HurtPopNumber healthbarfix.spr)
//   - Teammate overhead armor + health bars
//   - FreeType-atlas floating 3D combat damage numbers (replacing HurtPopNumber num.spr)
class WorldHudRenderer {
public:
    WorldHudRenderer() = default;
    ~WorldHudRenderer();

    bool Initialize();
    void Shutdown();
    bool IsReady() const { return ready_; }

    void Render(int viewportWidth, int viewportHeight);

private:
    struct Vertex {
        float x, y;
        float u, v;
        float r, g, b, a;
        float useTex; // 0.0 = solid rect, 1.0 = glyph atlas alpha mask
    };

    struct GlyphMetric {
        bool valid = false;
        float u0 = 0.0f, v0 = 0.0f, u1 = 0.0f, v1 = 0.0f;
        float width = 0.0f;
        float height = 0.0f;
        float bearingX = 0.0f;
        float bearingY = 0.0f;
        float advance = 0.0f;
    };

    bool CreateShaders();
    bool BuildDigitAtlas();
    void PushTriangle(float x0, float y0, float x1, float y1, float x2, float y2,
                      float r, float g, float b, float a);
    void PushQuad(float x, float y, float w, float h, float r, float g, float b, float a);
    void PushLine(float x0, float y0, float x1, float y1, float thick,
                  float r, float g, float b, float a);
    void PushTexturedQuad(float x, float y, float w, float h,
                          float u0, float v0, float u1, float v1,
                          float r, float g, float b, float a);
    void DrawNumberString(const char* text, float centerX, float baselineY, float scale,
                          float r, float g, float b, float a);

    gl::Api gl_{};
    bool ready_ = false;

    GLuint program_ = 0;
    GLuint vao_ = 0;
    GLuint vbo_ = 0;
    GLuint atlasTex_ = 0;

    GLint locViewport_ = -1;
    GLint locAtlas_ = -1;

    std::array<GlyphMetric, 128> glyphs_{};
    std::vector<Vertex> vertices_;
};

} // namespace sdiv
