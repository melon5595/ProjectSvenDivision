#pragma once

#include "render/gl_api.h"

#include <RmlUi/Core/RenderInterface.h>
#include <cstdint>

namespace sdiv {

class RmlRenderInterface final : public Rml::RenderInterface {
public:
    RmlRenderInterface() = default;
    ~RmlRenderInterface() override;

    bool Initialize();
    void Shutdown();
    bool IsReady() const { return ready_; }

    void BeginFrame(int viewportWidth, int viewportHeight, int uiWidth, int uiHeight, GLuint backdropBlurTex = 0);
    void EndFrame();
    void SetActiveWeaponIcon(GLuint texId) { activeWeaponIconTex_ = texId; }
    const gl::Api& GetGl() const { return gl_; }

    // Rml::RenderInterface
    Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex> vertices, Rml::Span<const int> indices) override;
    void RenderGeometry(Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation, Rml::TextureHandle texture) override;
    void ReleaseGeometry(Rml::CompiledGeometryHandle geometry) override;

    Rml::TextureHandle LoadTexture(Rml::Vector2i& texture_dimensions, const Rml::String& source) override;
    Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte> source, Rml::Vector2i source_dimensions) override;
    void ReleaseTexture(Rml::TextureHandle texture) override;

    void EnableScissorRegion(bool enable) override;
    void SetScissorRegion(Rml::Rectanglei region) override;

    void SetTransform(const Rml::Matrix4f* transform) override;

private:
    struct CompiledGeometry {
        GLuint vao = 0;
        GLuint vbo = 0;
        GLuint ebo = 0;
        GLsizei indexCount = 0;
    };

    bool CreatePrograms();
    void UpdateTransformUniform();

    gl::Api gl_{};
    bool ready_ = false;
    bool inFrame_ = false;

    GLuint programColor_ = 0;
    GLuint programTexture_ = 0;
    GLuint programBackdrop_ = 0;

    GLint locColorTransform_ = -1;
    GLint locColorTranslate_ = -1;
    GLint locTexTransform_ = -1;
    GLint locTexTranslate_ = -1;
    GLint locTexSampler_ = -1;
    GLint locBackdropTransform_ = -1;
    GLint locBackdropTranslate_ = -1;
    GLint locBackdropViewport_ = -1;
    GLint locBackdropSampler_ = -1;
    GLint locBackdropHasBlur_ = -1;
    GLint locBackdropAlpha_ = -1;

    GLuint backdropBlurTex_ = 0;
    GLuint activeWeaponIconTex_ = 0;
    int viewportWidth_ = 1280;
    int viewportHeight_ = 720;
    int uiWidth_ = 1280;
    int uiHeight_ = 720;
    Rml::Matrix4f projection_ = Rml::Matrix4f::Identity();
    Rml::Matrix4f transform_ = Rml::Matrix4f::Identity();
    bool hasTransform_ = false;

    // Per-frame GL state cache to avoid redundant shader/texture/uniform bindings across draw calls
    GLuint boundProgram_ = 0;
    GLuint boundTex_ = 0;
    bool transformUniformDirty_ = true;
    float lastGlassAlpha_ = -1.0f;
};

} // namespace sdiv
