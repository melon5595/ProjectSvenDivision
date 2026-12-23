#include "render/gl_api.h"

namespace sdiv::gl {

namespace {

template <typename Fn>
bool LoadProc(Fn& out, const char* name) {
    PROC p = wglGetProcAddress(name);
    if (!p) {
        HMODULE glMod = GetModuleHandleA("opengl32.dll");
        if (glMod) {
            p = GetProcAddress(glMod, name);
        }
    }
    out = reinterpret_cast<Fn>(p);
    return out != nullptr;
}

void SetCap(GLenum cap, GLboolean enabled) {
    if (enabled) glEnable(cap);
    else glDisable(cap);
}

} // namespace

bool Api::Load() {
    if (loaded) return true;
    if (!wglGetCurrentContext()) return false;

    bool ok = true;
    ok &= LoadProc(ActiveTexture, "glActiveTexture");
    ok &= LoadProc(AttachShader, "glAttachShader");
    ok &= LoadProc(BindBuffer, "glBindBuffer");
    ok &= LoadProc(BindVertexArray, "glBindVertexArray");
    ok &= LoadProc(BlendEquationSeparate, "glBlendEquationSeparate");
    ok &= LoadProc(BlendFuncSeparate, "glBlendFuncSeparate");
    ok &= LoadProc(BufferData, "glBufferData");
    ok &= LoadProc(CompileShader, "glCompileShader");
    ok &= LoadProc(CreateProgram, "glCreateProgram");
    ok &= LoadProc(CreateShader, "glCreateShader");
    ok &= LoadProc(DeleteBuffers, "glDeleteBuffers");
    ok &= LoadProc(DeleteProgram, "glDeleteProgram");
    ok &= LoadProc(DeleteShader, "glDeleteShader");
    ok &= LoadProc(DeleteVertexArrays, "glDeleteVertexArrays");
    ok &= LoadProc(EnableVertexAttribArray, "glEnableVertexAttribArray");
    ok &= LoadProc(GenBuffers, "glGenBuffers");
    ok &= LoadProc(GenVertexArrays, "glGenVertexArrays");
    ok &= LoadProc(GetProgramInfoLog, "glGetProgramInfoLog");
    ok &= LoadProc(GetProgramiv, "glGetProgramiv");
    ok &= LoadProc(GetShaderInfoLog, "glGetShaderInfoLog");
    ok &= LoadProc(GetShaderiv, "glGetShaderiv");
    ok &= LoadProc(GetUniformLocation, "glGetUniformLocation");
    ok &= LoadProc(LinkProgram, "glLinkProgram");
    ok &= LoadProc(ShaderSource, "glShaderSource");
    ok &= LoadProc(Uniform1f, "glUniform1f");
    ok &= LoadProc(Uniform1fv, "glUniform1fv");
    ok &= LoadProc(Uniform1i, "glUniform1i");
    ok &= LoadProc(Uniform2f, "glUniform2f");
    ok &= LoadProc(Uniform3f, "glUniform3f");
    ok &= LoadProc(Uniform4f, "glUniform4f");
    ok &= LoadProc(Uniform4fv, "glUniform4fv");
    ok &= LoadProc(UniformMatrix4fv, "glUniformMatrix4fv");
    ok &= LoadProc(UseProgram, "glUseProgram");
    ok &= LoadProc(VertexAttribPointer, "glVertexAttribPointer");

    // Optional on older GL 3.2 drivers; safe to be null
    LoadProc(BindSampler, "glBindSampler");
    LoadProc(GenerateMipmap, "glGenerateMipmap");

    loaded = ok;
    return loaded;
}

StateGuard::StateGuard(const Api& api) : api_(api) {
    glGetIntegerv(kCurrentProgram, &program_);
    glGetIntegerv(kVertexArrayBinding, &vao_);
    glGetIntegerv(kArrayBufferBinding, &arrayBuffer_);
    glGetIntegerv(kElementArrayBufferBinding, &elementBuffer_);
    glGetIntegerv(kPixelUnpackBufferBinding, &unpackBuffer_);
    glGetIntegerv(kActiveTexture, &activeTexture_);
    api_.ActiveTexture(kTexture0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex0_);
    if (api_.BindSampler) {
        glGetIntegerv(kSamplerBinding, &sampler0_);
    }
    glGetIntegerv(GL_VIEWPORT, viewport_);
    glGetIntegerv(GL_SCISSOR_BOX, scissor_);
    glGetIntegerv(kBlendSrcRgb, &blendSrcRgb_);
    glGetIntegerv(kBlendDstRgb, &blendDstRgb_);
    glGetIntegerv(kBlendSrcAlpha, &blendSrcAlpha_);
    glGetIntegerv(kBlendDstAlpha, &blendDstAlpha_);
    glGetIntegerv(kBlendEquationRgb, &blendEqRgb_);
    glGetIntegerv(kBlendEquationAlpha, &blendEqAlpha_);
    glGetBooleanv(GL_COLOR_WRITEMASK, colorMask_);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depthMask_);
    blendEnabled_ = glIsEnabled(GL_BLEND);
    depthEnabled_ = glIsEnabled(GL_DEPTH_TEST);
    stencilEnabled_ = glIsEnabled(GL_STENCIL_TEST);
    cullEnabled_ = glIsEnabled(GL_CULL_FACE);
    scissorEnabled_ = glIsEnabled(GL_SCISSOR_TEST);
    srgbEnabled_ = glIsEnabled(kFramebufferSrgb);
    discardEnabled_ = glIsEnabled(kRasterizerDiscard);
}

StateGuard::~StateGuard() {
    api_.UseProgram(program_);
    api_.BindVertexArray(vao_);
    api_.BindBuffer(kArrayBuffer, arrayBuffer_);
    api_.BindBuffer(kElementArrayBuffer, elementBuffer_);
    api_.BindBuffer(kPixelUnpackBuffer, unpackBuffer_);
    api_.ActiveTexture(kTexture0);
    glBindTexture(GL_TEXTURE_2D, tex0_);
    if (api_.BindSampler) {
        api_.BindSampler(0, sampler0_);
    }
    api_.ActiveTexture(activeTexture_);
    glViewport(viewport_[0], viewport_[1], viewport_[2], viewport_[3]);
    glScissor(scissor_[0], scissor_[1], scissor_[2], scissor_[3]);
    api_.BlendFuncSeparate(blendSrcRgb_, blendDstRgb_, blendSrcAlpha_, blendDstAlpha_);
    api_.BlendEquationSeparate(blendEqRgb_, blendEqAlpha_);
    glColorMask(colorMask_[0], colorMask_[1], colorMask_[2], colorMask_[3]);
    glDepthMask(depthMask_);
    SetCap(GL_BLEND, blendEnabled_);
    SetCap(GL_DEPTH_TEST, depthEnabled_);
    SetCap(GL_STENCIL_TEST, stencilEnabled_);
    SetCap(GL_CULL_FACE, cullEnabled_);
    SetCap(GL_SCISSOR_TEST, scissorEnabled_);
    SetCap(kFramebufferSrgb, srgbEnabled_);
    SetCap(kRasterizerDiscard, discardEnabled_);
}

} // namespace sdiv::gl
