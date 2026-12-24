#include "render/world_hud_renderer.h"
#include "core/cvars.h"
#include "core/plugin.h"
#include "data/usermsg_hook.h"
#include "data/world_tracker.h"

#include <ft2build.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>

namespace sdiv {

namespace {

constexpr const char* kWorldVsSrc = R"glsl(#version 330 core
layout(location = 0) in vec2 inPos;
layout(location = 1) in vec2 inUv;
layout(location = 2) in vec4 inCol;
layout(location = 3) in float inUseTex;

uniform vec2 uViewport;

out vec2 vUv;
out vec4 vCol;
out float vUseTex;

void main() {
    vec2 ndc = (inPos / max(uViewport, vec2(1.0))) * 2.0 - 1.0;
    ndc.y = -ndc.y;
    gl_Position = vec4(ndc, 0.0, 1.0);
    vUv = inUv;
    vCol = inCol;
    vUseTex = inUseTex;
}
)glsl";

constexpr const char* kWorldFsSrc = R"glsl(#version 330 core
in vec2 vUv;
in vec4 vCol;
in float vUseTex;

uniform sampler2D uAtlas;
out vec4 outColor;

void main() {
    float a = vCol.a;
    if (vUseTex > 0.5) {
        a *= texture(uAtlas, vUv).r;
    }
    if (a <= 0.004) discard;
    // Output premultiplied alpha to match RmlUi blend state
    outColor = vec4(vCol.rgb * a, a);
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
        Log("WorldHudRenderer shader error (%s): %s\n", label, log.c_str());
        api.DeleteShader(s);
        return 0;
    }
    return s;
}

std::string FindSystemFontForAtlas() {
    std::vector<std::string> candidates;
    const std::string assetDir = GetAssetRootDir();
    if (!assetDir.empty()) {
        candidates.push_back(assetDir + "\\fonts\\Rajdhani-SemiBold.ttf");
        candidates.push_back(assetDir + "\\fonts\\Rajdhani-Bold.ttf");
        candidates.push_back(assetDir + "\\fonts\\Rajdhani-Medium.ttf");
        candidates.push_back(assetDir + "\\fonts\\Rajdhani-Regular.ttf");
        candidates.push_back(assetDir + "\\fonts\\ui.ttf");
    }
    candidates.push_back("C:\\Windows\\Fonts\\seguisb.ttf");
    candidates.push_back("C:\\Windows\\Fonts\\segoeuib.ttf");
    candidates.push_back("C:\\Windows\\Fonts\\segoeui.ttf");
    candidates.push_back("C:\\Windows\\Fonts\\arialbd.ttf");

    std::error_code ec;
    for (const auto& p : candidates) {
        if (std::filesystem::exists(p, ec)) {
            return p;
        }
    }
    return {};
}

} // namespace

WorldHudRenderer::~WorldHudRenderer() {
    Shutdown();
}

bool WorldHudRenderer::Initialize() {
    if (ready_) return true;
    if (!gl_.Load()) return false;

    gl::StateGuard guard(gl_);
    if (!CreateShaders()) {
        Shutdown();
        return false;
    }

    gl_.GenVertexArrays(1, &vao_);
    gl_.GenBuffers(1, &vbo_);
    gl_.BindVertexArray(vao_);
    gl_.BindBuffer(gl::kArrayBuffer, vbo_);
    gl_.BufferData(gl::kArrayBuffer, 65536, nullptr, gl::kDynamicDraw);

    gl_.EnableVertexAttribArray(0);
    gl_.VertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<const void*>(offsetof(Vertex, x)));
    gl_.EnableVertexAttribArray(1);
    gl_.VertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<const void*>(offsetof(Vertex, u)));
    gl_.EnableVertexAttribArray(2);
    gl_.VertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<const void*>(offsetof(Vertex, r)));
    gl_.EnableVertexAttribArray(3);
    gl_.VertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<const void*>(offsetof(Vertex, useTex)));

    BuildDigitAtlas();
    vertices_.reserve(2048);
    ready_ = true;
    Log("WorldHudRenderer initialized (3D monster bars + teammate bars + FreeType damage numbers).\n");
    return true;
}

void WorldHudRenderer::Shutdown() {
    if (!ready_ && !program_ && !vao_ && !vbo_ && !atlasTex_) return;
    if (wglGetCurrentContext() && gl_.IsLoaded()) {
        gl::StateGuard guard(gl_);
        if (program_) { gl_.DeleteProgram(program_); program_ = 0; }
        if (vao_) { gl_.DeleteVertexArrays(1, &vao_); vao_ = 0; }
        if (vbo_) { gl_.DeleteBuffers(1, &vbo_); vbo_ = 0; }
        if (atlasTex_) { glDeleteTextures(1, &atlasTex_); atlasTex_ = 0; }
    }
    ready_ = false;
}

bool WorldHudRenderer::CreateShaders() {
    GLuint vs = CompileShader(gl_, gl::kVertexShader, kWorldVsSrc, "world_vs");
    GLuint fs = CompileShader(gl_, gl::kFragmentShader, kWorldFsSrc, "world_fs");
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
        gl_.DeleteProgram(program_);
        program_ = 0;
        return false;
    }

    locViewport_ = gl_.GetUniformLocation(program_, "uViewport");
    locAtlas_ = gl_.GetUniformLocation(program_, "uAtlas");
    return true;
}

bool WorldHudRenderer::BuildDigitAtlas() {
    std::string fontPath = FindSystemFontForAtlas();
    if (fontPath.empty()) return false;

    FT_Library ft = nullptr;
    if (FT_Init_FreeType(&ft) != 0) return false;

    FT_Face face = nullptr;
    if (FT_New_Face(ft, fontPath.c_str(), 0, &face) != 0) {
        FT_Done_FreeType(ft);
        return false;
    }
    Log("WorldHudRenderer 3D digit atlas font: %s\n", fontPath.c_str());

    constexpr int kPixelSize = 44;
    constexpr int kAtlasW = 512;
    constexpr int kAtlasH = 64;
    FT_Set_Pixel_Sizes(face, 0, kPixelSize);

    std::vector<uint8_t> pixels(static_cast<size_t>(kAtlasW) * static_cast<size_t>(kAtlasH), 0);
    const char* charset = "0123456789+-!x.m";

    int penX = 2;
    for (const char* p = charset; *p; ++p) {
        unsigned char ch = static_cast<unsigned char>(*p);
        if (FT_Load_Char(face, ch, FT_LOAD_RENDER) != 0) continue;

        const FT_GlyphSlot g = face->glyph;
        int gw = static_cast<int>(g->bitmap.width);
        int gh = static_cast<int>(g->bitmap.rows);

        if (penX + gw + 2 >= kAtlasW) break;

        for (int y = 0; y < gh && (y + 2) < kAtlasH; ++y) {
            const uint8_t* src = g->bitmap.buffer + y * g->bitmap.pitch;
            uint8_t* dst = pixels.data() + (y + 2) * kAtlasW + penX;
            for (int x = 0; x < gw; ++x) {
                dst[x] = src[x];
            }
        }

        GlyphMetric m{};
        m.valid = true;
        m.u0 = static_cast<float>(penX) / static_cast<float>(kAtlasW);
        m.v0 = 2.0f / static_cast<float>(kAtlasH);
        m.u1 = static_cast<float>(penX + gw) / static_cast<float>(kAtlasW);
        m.v1 = static_cast<float>(2 + gh) / static_cast<float>(kAtlasH);
        m.width = static_cast<float>(gw);
        m.height = static_cast<float>(gh);
        m.bearingX = static_cast<float>(g->bitmap_left);
        m.bearingY = static_cast<float>(g->bitmap_top);
        m.advance = static_cast<float>(g->advance.x >> 6);
        glyphs_[ch] = m;

        penX += gw + 4;
    }

    FT_Done_Face(face);
    FT_Done_FreeType(ft);

    glGenTextures(1, &atlasTex_);
    if (!atlasTex_) return false;
    gl_.ActiveTexture(gl::kTexture0);
    glBindTexture(GL_TEXTURE_2D, atlasTex_);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, gl::kClampToEdge);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, gl::kClampToEdge);
    // Use GL_RED single-channel atlas (shader reads .r)
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RED, kAtlasW, kAtlasH, 0, GL_RED, GL_UNSIGNED_BYTE, pixels.data());
    return true;
}

void WorldHudRenderer::PushTriangle(float x0, float y0, float x1, float y1, float x2, float y2,
                                    float r, float g, float b, float a) {
    if (a <= 0.004f) return;
    vertices_.push_back(Vertex{x0, y0, 0.0f, 0.0f, r, g, b, a, 0.0f});
    vertices_.push_back(Vertex{x1, y1, 0.0f, 0.0f, r, g, b, a, 0.0f});
    vertices_.push_back(Vertex{x2, y2, 0.0f, 0.0f, r, g, b, a, 0.0f});
}

void WorldHudRenderer::PushQuad(float x, float y, float w, float h, float r, float g, float b, float a) {
    if (w <= 0.0f || h <= 0.0f || a <= 0.004f) return;
    Vertex v0{x, y, 0.0f, 0.0f, r, g, b, a, 0.0f};
    Vertex v1{x + w, y, 1.0f, 0.0f, r, g, b, a, 0.0f};
    Vertex v2{x + w, y + h, 1.0f, 1.0f, r, g, b, a, 0.0f};
    Vertex v3{x, y + h, 0.0f, 1.0f, r, g, b, a, 0.0f};
    vertices_.push_back(v0);
    vertices_.push_back(v1);
    vertices_.push_back(v2);
    vertices_.push_back(v0);
    vertices_.push_back(v2);
    vertices_.push_back(v3);
}

void WorldHudRenderer::PushLine(float x0, float y0, float x1, float y1, float thick,
                                float r, float g, float b, float a) {
    if (a <= 0.004f || thick <= 0.0f) return;
    float dx = x1 - x0;
    float dy = y1 - y0;
    float len = std::sqrt(dx * dx + dy * dy);
    if (len <= 0.001f) return;
    float nx = -dy / len * (thick * 0.5f);
    float ny = dx / len * (thick * 0.5f);
    PushTriangle(x0 + nx, y0 + ny, x1 + nx, y1 + ny, x1 - nx, y1 - ny, r, g, b, a);
    PushTriangle(x0 + nx, y0 + ny, x1 - nx, y1 - ny, x0 - nx, y0 - ny, r, g, b, a);
}

void WorldHudRenderer::PushTexturedQuad(float x, float y, float w, float h,
                                        float u0, float v0, float u1, float v1,
                                        float r, float g, float b, float a) {
    if (w <= 0.0f || h <= 0.0f || a <= 0.004f) return;
    Vertex p0{x, y, u0, v0, r, g, b, a, 1.0f};
    Vertex p1{x + w, y, u1, v0, r, g, b, a, 1.0f};
    Vertex p2{x + w, y + h, u1, v1, r, g, b, a, 1.0f};
    Vertex p3{x, y + h, u0, v1, r, g, b, a, 1.0f};
    vertices_.push_back(p0);
    vertices_.push_back(p1);
    vertices_.push_back(p2);
    vertices_.push_back(p0);
    vertices_.push_back(p2);
    vertices_.push_back(p3);
}

void WorldHudRenderer::DrawNumberString(const char* text, float centerX, float baselineY, float scale,
                                        float r, float g, float b, float a) {
    if (!atlasTex_ || !text || !*text) return;

    float totalW = 0.0f;
    for (const char* p = text; *p; ++p) {
        const auto& gm = glyphs_[static_cast<unsigned char>(*p)];
        if (gm.valid) totalW += gm.advance * scale;
    }

    float curX = centerX - totalW * 0.5f;
    for (const char* p = text; *p; ++p) {
        const auto& gm = glyphs_[static_cast<unsigned char>(*p)];
        if (!gm.valid) continue;

        float gx = curX + gm.bearingX * scale;
        float gy = baselineY - gm.bearingY * scale;
        float gw = gm.width * scale;
        float gh = gm.height * scale;

        // Crisp dark drop shadow behind floating number
        PushTexturedQuad(gx + 1.5f, gy + 1.5f, gw, gh, gm.u0, gm.v0, gm.u1, gm.v1, 0.02f, 0.03f, 0.05f, a * 0.85f);
        // Primary bright numeral
        PushTexturedQuad(gx, gy, gw, gh, gm.u0, gm.v0, gm.u1, gm.v1, r, g, b, a);
        curX += gm.advance * scale;
    }
}

void WorldHudRenderer::Render(int viewportWidth, int viewportHeight) {
    if (!ready_ || viewportWidth <= 0 || viewportHeight <= 0) return;

    const auto& tracker = WorldTracker::Instance();
    const auto& mobBars = tracker.GetMobBars();
    const auto& dmgPops = tracker.GetDamagePops();
    const auto& squad3d = tracker.GetSquad3D();
    const auto& grenades = tracker.GetGrenades();

    if (mobBars.empty() && dmgPops.empty() && squad3d.empty() && grenades.empty()) {
        return;
    }

    const float dpi = std::clamp(static_cast<float>(viewportHeight) / 1080.0f, 0.72f, 2.0f);
    const double now = GetHudState().elapsedTime;
    vertices_.clear();

    // 1. Division 2 Frameless 3D Monster Overhead Health Bars (Ref 3: sleek thin bar + tiny end-bracket ticks!)
    if (IsWorldMobHpEnabled()) {
        for (const auto& b : mobBars) {
            if (!b.visible || b.alpha <= 0.02f) continue;

            float w = b.barWidthPx * dpi;
            float h = 3.8f * dpi;
            float x = b.screenX - w * 0.5f;
            float y = b.screenY - h * 0.5f;
            float a = b.alpha;

            // Soft drop shadow strip underneath (no heavy black box border!)
            PushQuad(x, y + h, w, 1.2f * dpi, 0.0f, 0.0f, 0.0f, 0.58f * a);
            // Subtle translucent dark track
            PushQuad(x, y, w, h, 0.06f, 0.08f, 0.11f, 0.44f * a);

            // White receding damage trail
            float trailW = w * std::clamp((std::max)(b.displayRatio, b.trailRatio), 0.0f, 1.0f);
            if (trailW > w * b.displayRatio + 0.5f) {
                PushQuad(x, y, trailW, h, 1.0f, 1.0f, 1.0f, 0.90f * a);
            }

            // Active health fill (Ref 3 palette: Gold-Yellow for Boss/Elite, Crimson for Hostile & Machine, Emerald for Ally)
            float fillW = w * std::clamp(b.displayRatio, 0.0f, 1.0f);
            float fr = 1.00f, fg = 0.28f, fb = 0.24f; // Hostile crimson (including hostile machines/turrets)
            if (b.isAlly) {
                fr = 0.26f; fg = 0.90f; fb = 0.54f;  // Emerald ally
            } else if (b.isBoss) {
                fr = 0.94f; fg = 0.78f; fb = 0.26f;  // Division 2 Elite/Boss gold-yellow (Ref 3!)
            } else if (b.displayRatio <= 0.25f) {
                fr = 1.00f; fg = 0.36f; fb = 0.14f;  // Critical orange-red
            }
            PushQuad(x, y, fillW, h, fr, fg, fb, 0.96f * a);

            // Signature Division 2 tiny end-bracket vertical ticks + corner pips (Ref 3)
            float tickW = (std::max)(1.3f, 1.4f * dpi);
            float tickH = h + 2.6f * dpi;
            PushQuad(x - tickW * 0.5f, y - 2.0f * dpi, tickW, tickH, 0.98f, 0.96f, 0.92f, 0.82f * a);
            PushQuad(x + w - tickW * 0.5f, y - 2.0f * dpi, tickW, tickH, 0.98f, 0.96f, 0.92f, 0.82f * a);
            // Tiny glowing crimson/gold corner accent pips at top of each end-tick
            float pipSz = (std::max)(1.6f, 1.8f * dpi);
            PushQuad(x - pipSz * 0.5f, y - 2.6f * dpi, pipSz, pipSz, fr, fg, fb, 0.92f * a);
            PushQuad(x + w - pipSz * 0.5f, y - 2.6f * dpi, pipSz, pipSz, fr, fg, fb, 0.92f * a);
        }
    }

    // 2. Division 2 3D Teammate Overhead Bars + Crimson ROGUE AGENT PvP Emblem
    if (IsSquad3dEnabled() || IsPvpRogueEnabled()) {
        const int baseHp = GetBaseMaxHealth();
        const int baseAp = GetBaseMaxArmor();
        const float tmScale = GetTm3dScale();
        const float tmAlphaBase = GetTm3dAlpha();
        const float pulse = 0.72f + 0.28f * std::sin(static_cast<float>(now) * 5.5f);
        for (const auto& tm : squad3d) {
            if (!tm.onScreen || !tm.showBar) continue;
            const float aMul = tmAlphaBase * (tm.behindWall ? 0.86f : 1.0f);

            if (tm.isRogue) {
                if (!IsPvpRogueEnabled()) continue;
                // Division 2 Dark Zone Crimson ROGUE AGENT Overhead Display
                float w = 82.0f * tm.screenScale * tmScale * dpi;
                float apH = 4.5f * tmScale * dpi;
                float hpH = 3.5f * tmScale * dpi;
                float cx = tm.screenX;
                float x = cx - w * 0.5f;
                float y = tm.screenY;

                // Crimson left Rogue status vertical bar
                PushQuad(x - 4.5f * tmScale * dpi, y - 1.0f, 2.8f * tmScale * dpi, apH + hpH + 3.5f * tmScale * dpi,
                         1.0f, 0.16f, 0.14f, 0.96f * pulse * aMul);

                if (tm.hasRogueVitals) {
                    // Live-elastic Division 2 Rogue barcode armor (6 white + dynamic blue bonus segments) + Crimson HP
                    constexpr int kBaseSegs = 6;
                    constexpr int kMaxBonusSegs = 10;
                    const float apStep = static_cast<float>(baseAp) / static_cast<float>(kBaseSegs);
                    const float curAp = static_cast<float>((std::max)(0, tm.armor));
                    const float overAp = (std::max)(0.0f, curAp - static_cast<float>(baseAp));
                    int bonusSegs = 0;
                    float bonusStep = apStep;
                    if (overAp > 0.01f) {
                        float exact = (overAp <= 6.0f * apStep) ? (overAp / apStep)
                                                                : (6.0f + (overAp - 6.0f * apStep) / (3.0f * apStep));
                        bonusSegs = std::clamp(static_cast<int>(std::lround(exact)), 1, kMaxBonusSegs);
                        bonusStep = overAp / static_cast<float>(bonusSegs);
                    }
                    const int totalSegs = kBaseSegs + bonusSegs;
                    float gap = ((totalSegs > 10) ? 1.0f : 1.5f) * tmScale * dpi;
                    float segW = (std::max)(1.5f, (w - gap * (totalSegs - 1)) / static_cast<float>(totalSegs));
                    for (int i = 0; i < totalSegs; ++i) {
                        const bool isBonus = (i >= kBaseSegs);
                        float sx = x + static_cast<float>(i) * (segW + gap);
                        PushQuad(sx, y, segW, apH, 0.10f, 0.03f, 0.03f, 0.58f * aMul);
                        float segFill = isBonus
                                            ? std::clamp((overAp - static_cast<float>(i - kBaseSegs) * bonusStep) / bonusStep, 0.0f, 1.0f)
                                            : std::clamp((curAp - static_cast<float>(i) * apStep) / apStep, 0.0f, 1.0f);
                        if (segFill > 0.01f) {
                            if (isBonus) {
                                PushQuad(sx, y, segW * segFill, apH, 0.28f, 0.72f, 1.0f, 0.96f * aMul);
                            } else {
                                PushQuad(sx, y, segW * segFill, apH, 0.98f, 0.96f, 0.96f, 0.96f * aMul);
                            }
                        }
                    }

                    // Crimson-Red Rogue Health Bar (with dynamic over-health scaling) + bright white right end-cap
                    float hy = y + apH + 1.5f * tmScale * dpi;
                    PushQuad(x, hy, w, hpH, 0.12f, 0.03f, 0.03f, 0.68f * aMul);
                    if (tm.health > baseHp) {
                        float denom = static_cast<float>(tm.health);
                        float baseW = w * (static_cast<float>(baseHp) / denom);
                        PushQuad(x, hy, baseW, hpH, 1.0f, 0.22f, 0.18f, 0.96f * aMul);
                        PushQuad(x + baseW, hy, w - baseW, hpH, 1.0f, 0.52f, 0.20f, 0.96f * aMul);
                    } else {
                        float hpRatio = std::clamp(static_cast<float>(tm.health) / static_cast<float>(baseHp), 0.0f, 1.0f);
                        PushQuad(x, hy, w * hpRatio, hpH, 1.0f, 0.22f, 0.18f, 0.96f * aMul);
                    }
                    PushQuad(x + w - 1.5f, hy - 0.5f, 1.8f, hpH + 1.5f, 1.0f, 0.88f, 0.88f, 0.95f * aMul);
                } else {
                    // Non-Nullplay server where engine hides HP/AP: crimson pulsing danger bar
                    PushQuad(x, y + 2.0f * tmScale * dpi, w, 3.5f * tmScale * dpi, 0.98f, 0.14f, 0.12f, 0.92f * pulse * aMul);
                }

                // Iconic Division 2 Rogue Skull Block centered above bar
                float s = 9.0f * tm.screenScale * tmScale * dpi;
                float bx = cx - s * 0.55f;
                float by = y - s * 1.15f;
                PushQuad(bx - 1.5f, by - 1.5f, s * 1.1f + 3.0f, s * 0.85f + 3.0f, 0.12f, 0.02f, 0.02f, 0.82f * aMul);
                PushQuad(bx, by, s * 1.1f, s * 0.85f, 1.0f, 0.18f, 0.14f, 0.96f * pulse * aMul);
                float eyeW = s * 0.24f;
                float eyeH = s * 0.24f;
                PushQuad(cx - s * 0.32f, by + s * 0.24f, eyeW, eyeH, 0.08f, 0.02f, 0.02f, 0.95f * aMul);
                PushQuad(cx + s * 0.08f, by + s * 0.24f, eyeW, eyeH, 0.08f, 0.02f, 0.02f, 0.95f * aMul);
                continue;
            }

            if (!IsSquad3dEnabled() || tm.health <= 0) continue;

            float w = 78.0f * tm.screenScale * tmScale * dpi;
            float apH = 4.5f * tmScale * dpi;
            float hpH = 3.2f * tmScale * dpi;
            float x = tm.screenX - w * 0.5f;
            float y = tm.screenY;

            // Left lime-green squad status tick
            bool lowHp = (tm.health * 100 <= baseHp * 30);
            PushQuad(x - 4.5f * tmScale * dpi, y - 1.0f, 2.5f * tmScale * dpi, apH + hpH + 3.5f * tmScale * dpi,
                     lowHp ? 1.0f : 0.65f, lowHp ? 0.48f : 0.90f, lowHp ? 0.14f : 0.22f, 0.95f * aMul);

            // Live-elastic Division 2 barcode armor (6 white base + dynamic compressed blue bonus bars)
            constexpr int kBaseSegs = 6;
            constexpr int kMaxBonusSegs = 10;
            const float apStep = static_cast<float>(baseAp) / static_cast<float>(kBaseSegs);
            const float curAp = static_cast<float>((std::max)(0, tm.armor));
            const float overAp = (std::max)(0.0f, curAp - static_cast<float>(baseAp));
            int bonusSegs = 0;
            float bonusStep = apStep;
            if (overAp > 0.01f) {
                float exact = (overAp <= 6.0f * apStep) ? (overAp / apStep)
                                                        : (6.0f + (overAp - 6.0f * apStep) / (3.0f * apStep));
                bonusSegs = std::clamp(static_cast<int>(std::lround(exact)), 1, kMaxBonusSegs);
                bonusStep = overAp / static_cast<float>(bonusSegs);
            }
            const int totalSegs = kBaseSegs + bonusSegs;
            float gap = ((totalSegs > 10) ? 1.0f : 1.5f) * tmScale * dpi;
            float segW = (std::max)(1.5f, (w - gap * (totalSegs - 1)) / static_cast<float>(totalSegs));
            for (int i = 0; i < totalSegs; ++i) {
                const bool isBonus = (i >= kBaseSegs);
                float sx = x + static_cast<float>(i) * (segW + gap);
                PushQuad(sx, y, segW, apH, 0.04f, 0.06f, 0.09f, 0.52f * aMul);
                float segFill = isBonus
                                    ? std::clamp((overAp - static_cast<float>(i - kBaseSegs) * bonusStep) / bonusStep, 0.0f, 1.0f)
                                    : std::clamp((curAp - static_cast<float>(i) * apStep) / apStep, 0.0f, 1.0f);
                if (segFill > 0.01f) {
                    if (isBonus) {
                        PushQuad(sx, y, segW * segFill, apH, 0.26f, 0.72f, 1.0f, 0.96f * aMul);
                    } else {
                        PushQuad(sx, y, segW * segFill, apH, 0.96f, 0.98f, 1.0f, 0.96f * aMul);
                    }
                }
            }

            // Division 2 Cyan-Blue Squad Health Bar + White Right End-Cap
            float hy = y + apH + 1.5f * tmScale * dpi;
            PushQuad(x, hy, w, hpH, 0.04f, 0.06f, 0.09f, 0.62f * aMul);
            float hpRatio = std::clamp(static_cast<float>(tm.health) / static_cast<float>(baseHp), 0.0f, 1.0f);
            if (tm.health > baseHp) {
                float denom = static_cast<float>(tm.health);
                float baseW = w * (static_cast<float>(baseHp) / denom);
                PushQuad(x, hy, baseW, hpH, 0.40f, 0.86f, 1.0f, 0.96f * aMul);
                PushQuad(x + baseW, hy, w - baseW, hpH, 0.30f, 0.92f, 0.55f, 0.96f * aMul);
            } else {
                PushQuad(x, hy, w * hpRatio, hpH,
                         lowHp ? 1.0f : 0.40f,
                         lowHp ? 0.28f : 0.86f,
                         lowHp ? 0.22f : 1.0f,
                         0.96f * aMul);
            }
            PushQuad(x + w - 1.5f, hy - 0.5f, 1.8f, hpH + 1.5f, 0.96f, 0.98f, 1.0f, 0.95f * aMul);
        }
    }

    // 3. Division 2 3D Floating Combat Damage Numbers (replacing HurtPopNumber num.spr)
    if (IsWorldDmgNumEnabled() && atlasTex_) {
        for (const auto& pop : dmgPops) {
            float age = static_cast<float>(now - pop.startTime);
            if (age < 0.0f || age >= pop.duration) continue;

            float sx = 0.0f, sy = 0.0f, dist = 0.0f;
            if (!WorldTracker::ProjectWorldToScreen(pop.worldPos, viewportWidth, viewportHeight, sx, sy, dist) || dist > 2000.0f) {
                continue;
            }

            float t = age / pop.duration;
            // Division 2 crisp punch-in scale (1.40 -> 1.00 in first 140ms) + smooth fade-out
            float punch = (age < 0.14f) ? (1.0f + 0.40f * (1.0f - age / 0.14f)) : 1.0f;
            float alpha = (t > 0.55f) ? std::clamp(1.0f - (t - 0.55f) / 0.45f, 0.0f, 1.0f) : 1.0f;
            // Gentle depth scaling: crisp ~1.00x-1.08x across close/mid combat, soft 0.86x floor at long sniper range
            float distScale = std::clamp(1.12f - dist * 0.00018f, 0.86f, 1.08f);

            const bool isHeavy = (pop.flags & 1) != 0;
            const bool isKill = (pop.flags & 2) != 0;
            const bool isAlly = (pop.flags & 4) != 0;
            const bool isHead = (pop.flags & 8) != 0;

            const float critMul = GetDmgCritScale();
            float baseScale = 0.44f * GetDmgNumScale() * dpi * distScale * punch;
            float cr = 0.97f, cg = 0.98f, cb = 1.0f; // Crisp white normal damage
            if (isKill) {
                baseScale *= critMul * 1.05f;
                cr = 1.0f; cg = 0.30f; cb = 0.24f;  // Crimson killing blow
            } else if (isHeavy || isHead) {
                baseScale *= critMul;
                cr = 1.0f; cg = 0.68f; cb = 0.16f;  // SHD Gold/Orange heavy/headshot hit
            } else if (isAlly) {
                cr = 0.30f; cg = 0.92f; cb = 0.54f; // Green ally hit
            }

            char numBuf[24];
            if (isKill) std::snprintf(numBuf, sizeof(numBuf), "%d!", pop.damage);
            else std::snprintf(numBuf, sizeof(numBuf), "%d", pop.damage);

            DrawNumberString(numBuf, sx, sy, baseScale, cr, cg, cb, alpha);
        }
    }

    // 4. Native Division 2 Grenade / Explosive Hazard Indicator (3D diamond + off-screen directional chevron ring)
    if (IsGrenadeWarnEnabled() && !grenades.empty()) {
        const float pulseFast = 0.68f + 0.32f * std::sin(static_cast<float>(now) * 14.0f);
        const float pulseRing = std::fmod(static_cast<float>(now) * 1.9f, 1.0f);
        for (const auto& g : grenades) {
            if (!g.visible) continue;
            const bool lethal = (g.distMeters <= 5.0f);
            const float fr = 1.00f;
            const float fg = lethal ? 0.20f : 0.56f;
            const float fb = lethal ? 0.16f : 0.10f;
            const float a = lethal ? (0.86f + 0.14f * pulseFast) : 0.92f;
            const float r = (lethal ? 16.5f : 14.5f) * dpi;
            const float cx = g.screenX;
            const float cy = g.screenY;

            // Expanding pulsing outer diamond shock ring
            const float pr = r * (1.12f + pulseRing * 0.65f);
            const float pa = (1.0f - pulseRing) * (lethal ? 0.72f : 0.45f);
            const float pThick = 1.6f * dpi;
            PushLine(cx, cy - pr, cx + pr, cy, pThick, fr, fg, fb, pa);
            PushLine(cx + pr, cy, cx, cy + pr, pThick, fr, fg, fb, pa);
            PushLine(cx, cy + pr, cx - pr, cy, pThick, fr, fg, fb, pa);
            PushLine(cx - pr, cy, cx, cy - pr, pThick, fr, fg, fb, pa);

            // Solid dark tactical diamond backing
            PushTriangle(cx, cy - r, cx + r, cy, cx, cy + r, 0.06f, 0.04f, 0.05f, 0.80f * a);
            PushTriangle(cx, cy - r, cx, cy + r, cx - r, cy, 0.06f, 0.04f, 0.05f, 0.80f * a);

            // Crisp SHD hazard diamond border
            const float bThick = (lethal ? 2.2f : 1.8f) * dpi;
            PushLine(cx, cy - r, cx + r, cy, bThick, fr, fg, fb, a);
            PushLine(cx + r, cy, cx, cy + r, bThick, fr, fg, fb, a);
            PushLine(cx, cy + r, cx - r, cy, bThick, fr, fg, fb, a);
            PushLine(cx - r, cy, cx, cy - r, bThick, fr, fg, fb, a);

            // Stylized grenade silhouette inside diamond (cap + lever + segmented body)
            const float bw = 7.4f * dpi;
            const float bh = 9.2f * dpi;
            PushQuad(cx - bw * 0.5f, cy - bh * 0.34f, bw, bh, fr, fg, fb, 0.96f * a);
            PushQuad(cx - bw * 0.5f, cy + bh * 0.05f, bw, 1.3f * dpi, 0.06f, 0.04f, 0.05f, 0.85f * a);
            PushQuad(cx - 2.2f * dpi, cy - bh * 0.64f, 4.4f * dpi, 2.8f * dpi, 0.98f, 0.96f, 0.92f, 0.95f * a);
            PushQuad(cx + 2.2f * dpi, cy - bh * 0.58f, 2.4f * dpi, 1.5f * dpi, 0.98f, 0.96f, 0.92f, 0.90f * a);

            // Off-screen directional chevron arrow pointing directly toward the grenade!
            if (g.offScreen) {
                const float ca = std::cos(g.dirAngleRad);
                const float sa = std::sin(g.dirAngleRad);
                const float px = -sa;
                const float py = ca;
                const float tipDist = r + 13.0f * dpi;
                const float baseDist = r + 4.5f * dpi;
                const float halfW = 6.2f * dpi;
                const float tx = cx + ca * tipDist;
                const float ty = cy + sa * tipDist;
                const float lx = cx + ca * baseDist + px * halfW;
                const float ly = cy + sa * baseDist + py * halfW;
                const float rx = cx + ca * baseDist - px * halfW;
                const float ry = cy + sa * baseDist - py * halfW;
                PushTriangle(tx, ty, lx, ly, rx, ry, fr, fg, fb, 0.96f * a);
            }

            // Crisp distance label underneath (e.g. "3.4m")
            if (atlasTex_) {
                char distBuf[16];
                std::snprintf(distBuf, sizeof(distBuf), "%.1fm", g.distMeters);
                DrawNumberString(distBuf, cx, cy + r + 14.0f * dpi, 0.31f * dpi,
                                 0.98f, lethal ? 0.86f : 0.95f, lethal ? 0.84f : 0.92f, a);
            }
        }
    }

    if (vertices_.empty()) return;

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

    gl_.UseProgram(program_);
    gl_.Uniform2f(locViewport_, static_cast<float>(viewportWidth), static_cast<float>(viewportHeight));
    gl_.Uniform1i(locAtlas_, 0);
    gl_.ActiveTexture(gl::kTexture0);
    glBindTexture(GL_TEXTURE_2D, atlasTex_);

    gl_.BindVertexArray(vao_);
    gl_.BindBuffer(gl::kArrayBuffer, vbo_);
    gl_.BufferData(gl::kArrayBuffer,
                   static_cast<gl::GLsizeiptr>(vertices_.size() * sizeof(Vertex)),
                   vertices_.data(),
                   gl::kDynamicDraw);
    glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(vertices_.size()));
}

} // namespace sdiv
