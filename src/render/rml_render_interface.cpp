#include "render/rml_render_interface.h"
#include "core/cvars.h"
#include "core/plugin.h"
#include "data/scoreboard_tracker.h"
#include "render/weapon_icon_cache.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace sdiv {

namespace {

constexpr const char* kVertexShaderSrc = R"glsl(#version 330 core
layout(location = 0) in vec2 inPosition;
layout(location = 1) in vec4 inColor;
layout(location = 2) in vec2 inTexCoord;

uniform mat4 uTransform;
uniform vec2 uTranslate;

out vec4 vColor;
out vec2 vTexCoord;

void main() {
    vColor = inColor;
    vTexCoord = inTexCoord;
    vec2 pos = inPosition + uTranslate;
    gl_Position = uTransform * vec4(pos, 0.0, 1.0);
}
)glsl";

constexpr const char* kFragColorSrc = R"glsl(#version 330 core
in vec4 vColor;
out vec4 outColor;

void main() {
    outColor = vColor;
}
)glsl";

constexpr const char* kFragTextureSrc = R"glsl(#version 330 core
in vec4 vColor;
in vec2 vTexCoord;
uniform sampler2D uTex;
out vec4 outColor;

void main() {
    outColor = texture(uTex, vTexCoord) * vColor;
}
)glsl";

constexpr Rml::TextureHandle kBackdropTextureHandle = static_cast<Rml::TextureHandle>(0xFFFFFFFEu);
constexpr Rml::TextureHandle kWeaponIconTextureHandle = static_cast<Rml::TextureHandle>(0xFFFFFFFDu);
constexpr Rml::TextureHandle kCachedWeaponIconFlag = static_cast<Rml::TextureHandle>(0x80000000u);

constexpr const char* kFragBackdropSrc = R"glsl(#version 330 core
in vec4 vColor;
in vec2 vTexCoord;
uniform sampler2D uTex;
uniform vec2 uViewport;
uniform int uHasBlur;
uniform float uGlassAlpha;
out vec4 outColor;

void main() {
    float alpha = clamp(uGlassAlpha, 0.15, 0.95) * vColor.a;
    vec3 baseRgb;
    if (uHasBlur != 0) {
        vec2 suv = clamp(gl_FragCoord.xy / max(uViewport, vec2(1.0)), vec2(0.002), vec2(0.998));
        vec3 bg = texture(uTex, suv).rgb;
        float luma = dot(bg, vec3(0.299, 0.587, 0.114));
        // Airy Division 2 frosted holographic glass: clear blurred backdrop + subtle cool tint
        baseRgb = mix(bg, vec3(luma), 0.20) * 0.72 + vec3(0.024, 0.032, 0.044);
        float grain = fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233))) * 43758.5453) - 0.5;
        baseRgb += grain * 0.011;
        float topSheen = smoothstep(0.18, 0.0, vTexCoord.y) * 0.075;
        float botShade = smoothstep(0.65, 1.0, vTexCoord.y) * 0.035;
        baseRgb += vec3(topSheen) - vec3(botShade);
    } else {
        baseRgb = vec3(0.045, 0.060, 0.080);
        alpha *= 0.85;
    }
    baseRgb = clamp(baseRgb, vec3(0.0), vec3(1.0));
    outColor = vec4(baseRgb * alpha, alpha);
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
        Log("Shader compile error (%s): %s\n", label, log.c_str());
        api.DeleteShader(shader);
        return 0;
    }
    return shader;
}

GLuint LinkProgram(const gl::Api& api, const char* vsSrc, const char* fsSrc, const char* label) {
    GLuint vs = CompileShader(api, gl::kVertexShader, vsSrc, label);
    GLuint fs = CompileShader(api, gl::kFragmentShader, fsSrc, label);
    if (!vs || !fs) {
        if (vs) api.DeleteShader(vs);
        if (fs) api.DeleteShader(fs);
        return 0;
    }
    GLuint prog = api.CreateProgram();
    api.AttachShader(prog, vs);
    api.AttachShader(prog, fs);
    api.LinkProgram(prog);
    api.DeleteShader(vs);
    api.DeleteShader(fs);

    GLint ok = 0;
    api.GetProgramiv(prog, gl::kLinkStatus, &ok);
    if (!ok) {
        GLint len = 0;
        api.GetProgramiv(prog, gl::kInfoLogLength, &len);
        std::string log(len > 0 ? len : 1, '\0');
        api.GetProgramInfoLog(prog, len, nullptr, log.data());
        Log("Program link error (%s): %s\n", label, log.c_str());
        api.DeleteProgram(prog);
        return 0;
    }
    return prog;
}

} // namespace

RmlRenderInterface::~RmlRenderInterface() {
    Shutdown();
}

bool RmlRenderInterface::Initialize() {
    if (ready_) return true;
    if (!gl_.Load()) {
        Log("OpenGL 3.3+ functions unavailable in current context.\n");
        return false;
    }

    gl::StateGuard guard(gl_);
    if (!CreatePrograms()) {
        return false;
    }

    ready_ = true;
    Log("RmlUi OpenGL 3.3 Core render interface initialized.\n");
    return true;
}

void RmlRenderInterface::Shutdown() {
    if (!ready_) return;
    if (wglGetCurrentContext() && gl_.IsLoaded()) {
        if (programColor_) {
            gl_.DeleteProgram(programColor_);
            programColor_ = 0;
        }
        if (programTexture_) {
            gl_.DeleteProgram(programTexture_);
            programTexture_ = 0;
        }
        if (programBackdrop_) {
            gl_.DeleteProgram(programBackdrop_);
            programBackdrop_ = 0;
        }
    }
    ready_ = false;
}

bool RmlRenderInterface::CreatePrograms() {
    programColor_ = LinkProgram(gl_, kVertexShaderSrc, kFragColorSrc, "rml_color");
    programTexture_ = LinkProgram(gl_, kVertexShaderSrc, kFragTextureSrc, "rml_texture");
    programBackdrop_ = LinkProgram(gl_, kVertexShaderSrc, kFragBackdropSrc, "rml_backdrop");
    if (!programColor_ || !programTexture_ || !programBackdrop_) {
        Shutdown();
        return false;
    }

    locColorTransform_ = gl_.GetUniformLocation(programColor_, "uTransform");
    locColorTranslate_ = gl_.GetUniformLocation(programColor_, "uTranslate");
    locTexTransform_ = gl_.GetUniformLocation(programTexture_, "uTransform");
    locTexTranslate_ = gl_.GetUniformLocation(programTexture_, "uTranslate");
    locTexSampler_ = gl_.GetUniformLocation(programTexture_, "uTex");

    locBackdropTransform_ = gl_.GetUniformLocation(programBackdrop_, "uTransform");
    locBackdropTranslate_ = gl_.GetUniformLocation(programBackdrop_, "uTranslate");
    locBackdropViewport_ = gl_.GetUniformLocation(programBackdrop_, "uViewport");
    locBackdropSampler_ = gl_.GetUniformLocation(programBackdrop_, "uTex");
    locBackdropHasBlur_ = gl_.GetUniformLocation(programBackdrop_, "uHasBlur");
    locBackdropAlpha_ = gl_.GetUniformLocation(programBackdrop_, "uGlassAlpha");
    return true;
}

void RmlRenderInterface::BeginFrame(int viewportWidth, int viewportHeight, int uiWidth, int uiHeight, GLuint backdropBlurTex) {
    if (!ready_ || viewportWidth <= 0 || viewportHeight <= 0 || uiWidth <= 0 || uiHeight <= 0) return;

    backdropBlurTex_ = backdropBlurTex;
    viewportWidth_ = viewportWidth;
    viewportHeight_ = viewportHeight;
    uiWidth_ = uiWidth;
    uiHeight_ = uiHeight;
    projection_ = Rml::Matrix4f::ProjectOrtho(
        0.0f,
        static_cast<float>(uiWidth_),
        static_cast<float>(uiHeight_),
        0.0f,
        -10000.0f,
        10000.0f);
    transform_ = projection_;
    hasTransform_ = false;
    inFrame_ = true;
    boundProgram_ = 0;
    boundTex_ = 0xFFFFFFFFu;
    transformUniformDirty_ = true;
    lastGlassAlpha_ = GetGlassAlpha();

    glViewport(0, 0, viewportWidth_, viewportHeight_);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(gl::kFramebufferSrgb);
    glDisable(gl::kRasterizerDiscard);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_FALSE);

    // RmlUi 6 outputs premultiplied alpha vertices & textures
    glEnable(GL_BLEND);
    gl_.BlendEquationSeparate(gl::kFuncAdd, gl::kFuncAdd);
    gl_.BlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    gl_.ActiveTexture(gl::kTexture0);
    if (gl_.BindSampler) {
        gl_.BindSampler(0, 0);
    }
}

void RmlRenderInterface::EndFrame() {
    inFrame_ = false;
}

Rml::CompiledGeometryHandle RmlRenderInterface::CompileGeometry(
    Rml::Span<const Rml::Vertex> vertices,
    Rml::Span<const int> indices) {
    if (!ready_ || vertices.empty() || indices.empty()) {
        return 0;
    }

    // Minimal VAO/VBO guard ONLY when called outside BeginFrame/EndFrame (avoids 28 glGet* driver stalls per geometry!)
    GLint prevVao = 0, prevVbo = 0;
    if (!inFrame_) {
        glGetIntegerv(gl::kVertexArrayBinding, &prevVao);
        glGetIntegerv(gl::kArrayBufferBinding, &prevVbo);
    }

    auto* geom = new CompiledGeometry();
    gl_.GenVertexArrays(1, &geom->vao);
    gl_.GenBuffers(1, &geom->vbo);
    gl_.GenBuffers(1, &geom->ebo);

    gl_.BindVertexArray(geom->vao);
    gl_.BindBuffer(gl::kArrayBuffer, geom->vbo);
    gl_.BufferData(gl::kArrayBuffer,
                   static_cast<gl::GLsizeiptr>(vertices.size() * sizeof(Rml::Vertex)),
                   vertices.data(),
                   gl::kStaticDraw);

    gl_.BindBuffer(gl::kElementArrayBuffer, geom->ebo);
    gl_.BufferData(gl::kElementArrayBuffer,
                   static_cast<gl::GLsizeiptr>(indices.size() * sizeof(int)),
                   indices.data(),
                   gl::kStaticDraw);

    gl_.EnableVertexAttribArray(0);
    gl_.VertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Rml::Vertex),
                            reinterpret_cast<const void*>(offsetof(Rml::Vertex, position)));

    gl_.EnableVertexAttribArray(1);
    gl_.VertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Rml::Vertex),
                            reinterpret_cast<const void*>(offsetof(Rml::Vertex, colour)));

    gl_.EnableVertexAttribArray(2);
    gl_.VertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(Rml::Vertex),
                            reinterpret_cast<const void*>(offsetof(Rml::Vertex, tex_coord)));

    if (!inFrame_) {
        gl_.BindVertexArray(static_cast<GLuint>(prevVao));
        gl_.BindBuffer(gl::kArrayBuffer, static_cast<GLuint>(prevVbo));
    }

    geom->indexCount = static_cast<GLsizei>(indices.size());
    return reinterpret_cast<Rml::CompiledGeometryHandle>(geom);
}

void RmlRenderInterface::RenderGeometry(
    Rml::CompiledGeometryHandle handle,
    Rml::Vector2f translation,
    Rml::TextureHandle texture) {
    if (!ready_ || !handle) return;
    auto* geom = reinterpret_cast<CompiledGeometry*>(handle);

    if (texture == kBackdropTextureHandle) {
        if (boundProgram_ != programBackdrop_) {
            gl_.UseProgram(programBackdrop_);
            boundProgram_ = programBackdrop_;
            gl_.UniformMatrix4fv(locBackdropTransform_, 1, GL_FALSE, transform_.data());
            gl_.Uniform2f(locBackdropViewport_, static_cast<float>(viewportWidth_), static_cast<float>(viewportHeight_));
            gl_.Uniform1i(locBackdropSampler_, 0);
            gl_.Uniform1i(locBackdropHasBlur_, backdropBlurTex_ != 0 ? 1 : 0);
            gl_.Uniform1f(locBackdropAlpha_, lastGlassAlpha_);
            transformUniformDirty_ = false;
        } else if (transformUniformDirty_) {
            gl_.UniformMatrix4fv(locBackdropTransform_, 1, GL_FALSE, transform_.data());
            transformUniformDirty_ = false;
        }
        gl_.Uniform2f(locBackdropTranslate_, translation.x, translation.y);
        if (boundTex_ != backdropBlurTex_) {
            glBindTexture(GL_TEXTURE_2D, backdropBlurTex_);
            boundTex_ = backdropBlurTex_;
        }
    } else if (texture != 0) {
        GLuint glTex = 0;
        if (texture == kWeaponIconTextureHandle) {
            glTex = activeWeaponIconTex_;
        } else if ((texture & kCachedWeaponIconFlag) != 0) {
            glTex = static_cast<GLuint>(texture & ~kCachedWeaponIconFlag);
        } else {
            glTex = static_cast<GLuint>(texture);
        }
        if (!glTex) return;

        if (boundProgram_ != programTexture_) {
            gl_.UseProgram(programTexture_);
            boundProgram_ = programTexture_;
            gl_.UniformMatrix4fv(locTexTransform_, 1, GL_FALSE, transform_.data());
            gl_.Uniform1i(locTexSampler_, 0);
            transformUniformDirty_ = false;
        } else if (transformUniformDirty_) {
            gl_.UniformMatrix4fv(locTexTransform_, 1, GL_FALSE, transform_.data());
            transformUniformDirty_ = false;
        }
        gl_.Uniform2f(locTexTranslate_, translation.x, translation.y);
        if (boundTex_ != glTex) {
            glBindTexture(GL_TEXTURE_2D, glTex);
            boundTex_ = glTex;
        }
    } else {
        if (boundProgram_ != programColor_) {
            gl_.UseProgram(programColor_);
            boundProgram_ = programColor_;
            gl_.UniformMatrix4fv(locColorTransform_, 1, GL_FALSE, transform_.data());
            transformUniformDirty_ = false;
        } else if (transformUniformDirty_) {
            gl_.UniformMatrix4fv(locColorTransform_, 1, GL_FALSE, transform_.data());
            transformUniformDirty_ = false;
        }
        gl_.Uniform2f(locColorTranslate_, translation.x, translation.y);
    }

    gl_.BindVertexArray(geom->vao);
    glDrawElements(GL_TRIANGLES, geom->indexCount, GL_UNSIGNED_INT, nullptr);
}

void RmlRenderInterface::ReleaseGeometry(Rml::CompiledGeometryHandle handle) {
    if (!handle) return;
    auto* geom = reinterpret_cast<CompiledGeometry*>(handle);
    if (ready_ && wglGetCurrentContext()) {
        // Zero glGet* driver stalls: DeleteVertexArrays / DeleteBuffers safely clean up GPU buffers directly
        if (geom->vao) gl_.DeleteVertexArrays(1, &geom->vao);
        if (geom->vbo) gl_.DeleteBuffers(1, &geom->vbo);
        if (geom->ebo) gl_.DeleteBuffers(1, &geom->ebo);
    }
    delete geom;
}

Rml::TextureHandle RmlRenderInterface::LoadTexture(Rml::Vector2i& texture_dimensions, const Rml::String& source) {
    if (source.find("$backdrop_blur") != Rml::String::npos) {
        texture_dimensions = Rml::Vector2i(16, 16);
        return kBackdropTextureHandle;
    }
    if (source.find("$weapon_icon") != Rml::String::npos) {
        texture_dimensions = Rml::Vector2i(170, 45);
        return kWeaponIconTextureHandle;
    }
    const size_t wpnAt = source.find("$wpn_icon:");
    if (wpnAt != Rml::String::npos && ready_) {
        std::string sprName = source.substr(wpnAt + 10);
        if (const CachedWeaponIcon* icon = WeaponIconCache::Instance().GetOrLoad(gl_, sprName, SpriteIconKind::Weapon)) {
            if (icon->texId) {
                texture_dimensions = Rml::Vector2i(icon->width, icon->height);
                return static_cast<Rml::TextureHandle>(icon->texId) | kCachedWeaponIconFlag;
            }
        }
        return 0;
    }
    const size_t ammo2At = source.find("$ammo2_icon:");
    if (ammo2At != Rml::String::npos && ready_) {
        std::string sprName = source.substr(ammo2At + 12);
        if (const CachedWeaponIcon* icon = WeaponIconCache::Instance().GetOrLoad(gl_, sprName, SpriteIconKind::Ammo2)) {
            if (icon->texId) {
                texture_dimensions = Rml::Vector2i(icon->width, icon->height);
                return static_cast<Rml::TextureHandle>(icon->texId) | kCachedWeaponIconFlag;
            }
        }
        return 0;
    }
    const size_t ammoAt = source.find("$ammo_icon:");
    if (ammoAt != Rml::String::npos && ready_) {
        std::string sprName = source.substr(ammoAt + 11);
        if (const CachedWeaponIcon* icon = WeaponIconCache::Instance().GetOrLoad(gl_, sprName, SpriteIconKind::Ammo)) {
            if (icon->texId) {
                texture_dimensions = Rml::Vector2i(icon->width, icon->height);
                return static_cast<Rml::TextureHandle>(icon->texId) | kCachedWeaponIconFlag;
            }
        }
        return 0;
    }
    const size_t avAt = source.find("$steam_avatar:");
    if (avAt != Rml::String::npos && ready_) {
        uint64_t sid = std::strtoull(source.c_str() + avAt + 14, nullptr, 10);
        if (sid != 0) {
            if (GLuint texId = ScoreboardTracker::Instance().GetAvatarTexture(sid)) {
                texture_dimensions = Rml::Vector2i(64, 64);
                return static_cast<Rml::TextureHandle>(texId) | kCachedWeaponIconFlag;
            }
        }
        return 0;
    }

    // Native zero-dependency 24/32-bit TGA icon loader (supports pure-white templates + RmlUi image-color)
    if (ready_ && source.size() >= 4) {
        std::string ext = source.substr(source.size() - 4);
        for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (ext == ".tga") {
            std::filesystem::path p(source);
            std::error_code ec;
            if (!std::filesystem::exists(p, ec)) {
                std::string rel = source;
                while (rel.rfind("../", 0) == 0 || rel.rfind("..\\", 0) == 0) {
                    rel = rel.substr(3);
                }
                p = std::filesystem::path(GetAssetRootDir()) / rel;
                if (!std::filesystem::exists(p, ec)) {
                    p = std::filesystem::path(GetAssetRootDir()) / "ui" / source;
                }
            }
            std::ifstream ifs(p, std::ios::binary);
            if (ifs) {
                std::vector<uint8_t> buf((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
                if (buf.size() >= 18) {
                    uint8_t idLen = buf[0];
                    uint8_t colorMapType = buf[1];
                    uint8_t imgType = buf[2];
                    int w = static_cast<int>(buf[12] | (buf[13] << 8));
                    int h = static_cast<int>(buf[14] | (buf[15] << 8));
                    int bpp = buf[16];
                    uint8_t desc = buf[17];
                    bool topOrigin = (desc & 0x20) != 0;
                    if (colorMapType == 0 && imgType == 2 && (bpp == 24 || bpp == 32) &&
                        w > 0 && h > 0 && w <= 2048 && h <= 2048) {
                        size_t bytesPerPx = static_cast<size_t>(bpp / 8);
                        size_t dataOff = 18u + idLen;
                        size_t needBytes = dataOff + static_cast<size_t>(w) * static_cast<size_t>(h) * bytesPerPx;
                        if (buf.size() >= needBytes) {
                            std::vector<Rml::byte> rgba(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u, 0);
                            for (int y = 0; y < h; ++y) {
                                int srcY = topOrigin ? y : (h - 1 - y);
                                const uint8_t* srcRow = buf.data() + dataOff + static_cast<size_t>(srcY) * static_cast<size_t>(w) * bytesPerPx;
                                Rml::byte* dstRow = rgba.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 4u;
                                for (int x = 0; x < w; ++x) {
                                    uint8_t b = srcRow[x * bytesPerPx + 0];
                                    uint8_t g = srcRow[x * bytesPerPx + 1];
                                    uint8_t r = srcRow[x * bytesPerPx + 2];
                                    uint8_t a = (bpp == 32) ? srcRow[x * bytesPerPx + 3] : 255;
                                    // Premultiplied RGBA matching RmlUi 6 blend state
                                    dstRow[x * 4 + 0] = static_cast<Rml::byte>((r * a) / 255);
                                    dstRow[x * 4 + 1] = static_cast<Rml::byte>((g * a) / 255);
                                    dstRow[x * 4 + 2] = static_cast<Rml::byte>((b * a) / 255);
                                    dstRow[x * 4 + 3] = a;
                                }
                            }
                            texture_dimensions = Rml::Vector2i(w, h);
                            return GenerateTexture(Rml::Span<const Rml::byte>(rgba.data(), rgba.size()), texture_dimensions);
                        }
                    }
                }
            }
        }
    }

    DebugLog("LoadTexture requested for '%s'.\n", source.c_str());
    return 0;
}

Rml::TextureHandle RmlRenderInterface::GenerateTexture(Rml::Span<const Rml::byte> source, Rml::Vector2i source_dimensions) {
    if (!ready_ || source.empty() || source_dimensions.x <= 0 || source_dimensions.y <= 0) {
        return 0;
    }

    gl::StateGuard guard(gl_);
    gl_.BindBuffer(gl::kPixelUnpackBuffer, 0);
    gl_.ActiveTexture(gl::kTexture0);

    GLuint texId = 0;
    glGenTextures(1, &texId);
    if (!texId) return 0;

    glBindTexture(GL_TEXTURE_2D, texId);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, source_dimensions.x, source_dimensions.y, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, source.data());
    if (gl_.GenerateMipmap) {
        gl_.GenerateMipmap(GL_TEXTURE_2D);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    } else {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, gl::kClampToEdge);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, gl::kClampToEdge);

    return static_cast<Rml::TextureHandle>(texId);
}

void RmlRenderInterface::ReleaseTexture(Rml::TextureHandle texture) {
    if (!texture || texture == kBackdropTextureHandle || texture == kWeaponIconTextureHandle ||
        (texture & kCachedWeaponIconFlag) != 0) {
        return;
    }
    if (ready_ && wglGetCurrentContext()) {
        GLuint texId = static_cast<GLuint>(texture);
        glDeleteTextures(1, &texId);
    }
}

void RmlRenderInterface::EnableScissorRegion(bool enable) {
    if (enable) glEnable(GL_SCISSOR_TEST);
    else glDisable(GL_SCISSOR_TEST);
}

void RmlRenderInterface::SetScissorRegion(Rml::Rectanglei region) {
    float sx = static_cast<float>(viewportWidth_) / static_cast<float>((std::max)(1, uiWidth_));
    float sy = static_cast<float>(viewportHeight_) / static_cast<float>((std::max)(1, uiHeight_));
    int left = static_cast<int>(std::floor(static_cast<float>(region.Left()) * sx));
    int right = static_cast<int>(std::ceil(static_cast<float>(region.Right()) * sx));
    int top = static_cast<int>(std::floor(static_cast<float>(region.Top()) * sy));
    int bottomPx = static_cast<int>(std::ceil(static_cast<float>(region.Bottom()) * sy));
    int width = (std::max)(0, right - left);
    int height = (std::max)(0, bottomPx - top);
    int glBottom = viewportHeight_ - bottomPx;
    glScissor(left, glBottom, width, height);
}

void RmlRenderInterface::SetTransform(const Rml::Matrix4f* transform) {
    if (transform) {
        transform_ = projection_ * (*transform);
        hasTransform_ = true;
    } else {
        transform_ = projection_;
        hasTransform_ = false;
    }
    transformUniformDirty_ = true;
}

} // namespace sdiv
