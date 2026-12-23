#pragma once

#include <windows.h>
#include <GL/gl.h>
#include <cstddef>
#include <cstdint>

namespace sdiv::gl {

// OpenGL 3.3 Core constants not present in legacy Windows <GL/gl.h>
constexpr GLenum kArrayBuffer = 0x8892;
constexpr GLenum kElementArrayBuffer = 0x8893;
constexpr GLenum kStaticDraw = 0x88E4;
constexpr GLenum kDynamicDraw = 0x88E8;
constexpr GLenum kVertexShader = 0x8B31;
constexpr GLenum kFragmentShader = 0x8B30;
constexpr GLenum kCompileStatus = 0x8B81;
constexpr GLenum kLinkStatus = 0x8B82;
constexpr GLenum kInfoLogLength = 0x8B84;
constexpr GLenum kTexture0 = 0x84C0;
constexpr GLenum kClampToEdge = 0x812F;
constexpr GLenum kActiveTexture = 0x84E0;
constexpr GLenum kCurrentProgram = 0x8B8D;
constexpr GLenum kVertexArrayBinding = 0x85B5;
constexpr GLenum kArrayBufferBinding = 0x8894;
constexpr GLenum kElementArrayBufferBinding = 0x8895;
constexpr GLenum kPixelUnpackBuffer = 0x88EC;
constexpr GLenum kPixelUnpackBufferBinding = 0x88EF;
constexpr GLenum kSamplerBinding = 0x8919;
constexpr GLenum kBlendSrcRgb = 0x80C9;
constexpr GLenum kBlendDstRgb = 0x80C8;
constexpr GLenum kBlendSrcAlpha = 0x80CB;
constexpr GLenum kBlendDstAlpha = 0x80CA;
constexpr GLenum kBlendEquationRgb = 0x8009;
constexpr GLenum kBlendEquationAlpha = 0x883D;
constexpr GLenum kFuncAdd = 0x8006;
constexpr GLenum kFramebufferSrgb = 0x8DB9;
constexpr GLenum kRasterizerDiscard = 0x8C89;

using GLchar = char;
using GLsizeiptr = ptrdiff_t;

struct Api {
    void (APIENTRY* ActiveTexture)(GLenum texture) = nullptr;
    void (APIENTRY* AttachShader)(GLuint program, GLuint shader) = nullptr;
    void (APIENTRY* BindBuffer)(GLenum target, GLuint buffer) = nullptr;
    void (APIENTRY* BindSampler)(GLuint unit, GLuint sampler) = nullptr;
    void (APIENTRY* BindVertexArray)(GLuint array) = nullptr;
    void (APIENTRY* BlendEquationSeparate)(GLenum modeRGB, GLenum modeAlpha) = nullptr;
    void (APIENTRY* BlendFuncSeparate)(GLenum srcRGB, GLenum dstRGB, GLenum srcAlpha, GLenum dstAlpha) = nullptr;
    void (APIENTRY* BufferData)(GLenum target, GLsizeiptr size, const void* data, GLenum usage) = nullptr;
    void (APIENTRY* CompileShader)(GLuint shader) = nullptr;
    GLuint (APIENTRY* CreateProgram)() = nullptr;
    GLuint (APIENTRY* CreateShader)(GLenum type) = nullptr;
    void (APIENTRY* DeleteBuffers)(GLsizei n, const GLuint* buffers) = nullptr;
    void (APIENTRY* DeleteProgram)(GLuint program) = nullptr;
    void (APIENTRY* DeleteShader)(GLuint shader) = nullptr;
    void (APIENTRY* DeleteVertexArrays)(GLsizei n, const GLuint* arrays) = nullptr;
    void (APIENTRY* EnableVertexAttribArray)(GLuint index) = nullptr;
    void (APIENTRY* GenBuffers)(GLsizei n, GLuint* buffers) = nullptr;
    void (APIENTRY* GenerateMipmap)(GLenum target) = nullptr;
    void (APIENTRY* GenVertexArrays)(GLsizei n, GLuint* arrays) = nullptr;
    void (APIENTRY* GetProgramInfoLog)(GLuint program, GLsizei maxLength, GLsizei* length, GLchar* infoLog) = nullptr;
    void (APIENTRY* GetProgramiv)(GLuint program, GLenum pname, GLint* params) = nullptr;
    void (APIENTRY* GetShaderInfoLog)(GLuint shader, GLsizei maxLength, GLsizei* length, GLchar* infoLog) = nullptr;
    void (APIENTRY* GetShaderiv)(GLuint shader, GLenum pname, GLint* params) = nullptr;
    GLint (APIENTRY* GetUniformLocation)(GLuint program, const GLchar* name) = nullptr;
    void (APIENTRY* LinkProgram)(GLuint program) = nullptr;
    void (APIENTRY* ShaderSource)(GLuint shader, GLsizei count, const GLchar* const* string, const GLint* length) = nullptr;
    void (APIENTRY* Uniform1f)(GLint location, GLfloat v0) = nullptr;
    void (APIENTRY* Uniform1fv)(GLint location, GLsizei count, const GLfloat* value) = nullptr;
    void (APIENTRY* Uniform1i)(GLint location, GLint v0) = nullptr;
    void (APIENTRY* Uniform2f)(GLint location, GLfloat v0, GLfloat v1) = nullptr;
    void (APIENTRY* Uniform3f)(GLint location, GLfloat v0, GLfloat v1, GLfloat v2) = nullptr;
    void (APIENTRY* Uniform4f)(GLint location, GLfloat v0, GLfloat v1, GLfloat v2, GLfloat v3) = nullptr;
    void (APIENTRY* Uniform4fv)(GLint location, GLsizei count, const GLfloat* value) = nullptr;
    void (APIENTRY* UniformMatrix4fv)(GLint location, GLsizei count, GLboolean transpose, const GLfloat* value) = nullptr;
    void (APIENTRY* UseProgram)(GLuint program) = nullptr;
    void (APIENTRY* VertexAttribPointer)(GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride, const void* pointer) = nullptr;

    bool Load();
    bool IsLoaded() const { return loaded; }

private:
    bool loaded = false;
};

// RAII guard preserving GL state so we never corrupt MetaHookSv Renderer or vanilla GoldSrc GL.
class StateGuard {
public:
    explicit StateGuard(const Api& api);
    ~StateGuard();

    StateGuard(const StateGuard&) = delete;
    StateGuard& operator=(const StateGuard&) = delete;

private:
    const Api& api_;
    GLint program_ = 0;
    GLint vao_ = 0;
    GLint arrayBuffer_ = 0;
    GLint elementBuffer_ = 0;
    GLint unpackBuffer_ = 0;
    GLint activeTexture_ = 0;
    GLint tex0_ = 0;
    GLint sampler0_ = 0;
    GLint viewport_[4] = {};
    GLint scissor_[4] = {};
    GLint blendSrcRgb_ = 0;
    GLint blendDstRgb_ = 0;
    GLint blendSrcAlpha_ = 0;
    GLint blendDstAlpha_ = 0;
    GLint blendEqRgb_ = 0;
    GLint blendEqAlpha_ = 0;
    GLboolean colorMask_[4] = {};
    GLboolean depthMask_ = GL_FALSE;
    GLboolean blendEnabled_ = GL_FALSE;
    GLboolean depthEnabled_ = GL_FALSE;
    GLboolean stencilEnabled_ = GL_FALSE;
    GLboolean cullEnabled_ = GL_FALSE;
    GLboolean scissorEnabled_ = GL_FALSE;
    GLboolean srgbEnabled_ = GL_FALSE;
    GLboolean discardEnabled_ = GL_FALSE;
};

} // namespace sdiv::gl
