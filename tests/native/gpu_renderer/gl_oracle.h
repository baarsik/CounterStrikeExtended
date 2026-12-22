#pragma once

#include "test_support.h"
#include <SDL3/SDL_opengl.h>
#include <SDL3/SDL_opengl_glext.h>

// OpenGL functions the parity oracles call beyond version 1.1, which is all that opengl32 exports on Windows.
#define CSE_GL_ORACLE_FUNCTIONS(X) \
    X(GenFramebuffersEXT, GENFRAMEBUFFERSEXT) \
    X(BindFramebufferEXT, BINDFRAMEBUFFEREXT) \
    X(DeleteFramebuffersEXT, DELETEFRAMEBUFFERSEXT) \
    X(CheckFramebufferStatusEXT, CHECKFRAMEBUFFERSTATUSEXT) \
    X(FramebufferRenderbufferEXT, FRAMEBUFFERRENDERBUFFEREXT) \
    X(GenRenderbuffersEXT, GENRENDERBUFFERSEXT) \
    X(BindRenderbufferEXT, BINDRENDERBUFFEREXT) \
    X(DeleteRenderbuffersEXT, DELETERENDERBUFFERSEXT) \
    X(RenderbufferStorageEXT, RENDERBUFFERSTORAGEEXT) \
    X(CreateShader, CREATESHADER) \
    X(ShaderSource, SHADERSOURCE) \
    X(CompileShader, COMPILESHADER) \
    X(GetShaderiv, GETSHADERIV) \
    X(GetShaderInfoLog, GETSHADERINFOLOG) \
    X(DeleteShader, DELETESHADER) \
    X(CreateProgram, CREATEPROGRAM) \
    X(AttachShader, ATTACHSHADER) \
    X(LinkProgram, LINKPROGRAM) \
    X(GetProgramiv, GETPROGRAMIV) \
    X(UseProgram, USEPROGRAM) \
    X(DeleteProgram, DELETEPROGRAM) \
    X(GetUniformLocation, GETUNIFORMLOCATION) \
    X(Uniform1i, UNIFORM1I) \
    X(Uniform1f, UNIFORM1F) \
    X(Uniform2f, UNIFORM2F) \
    X(Uniform3fv, UNIFORM3FV) \
    X(Uniform4fv, UNIFORM4FV) \
    X(GetAttribLocation, GETATTRIBLOCATION) \
    X(EnableVertexAttribArray, ENABLEVERTEXATTRIBARRAY) \
    X(DisableVertexAttribArray, DISABLEVERTEXATTRIBARRAY) \
    X(VertexAttribPointer, VERTEXATTRIBPOINTER)

namespace cse {
namespace render {
namespace fixture {
namespace gl {
#define CSE_GL_ORACLE_DECLARE(name, type) inline PFNGL##type##PROC name = nullptr;
CSE_GL_ORACLE_FUNCTIONS(CSE_GL_ORACLE_DECLARE)
#undef CSE_GL_ORACLE_DECLARE
}

// Needs a current context. The oracle's renderer is printed because its rounding decides the measured deltas.
inline void LoadGlOracle() {
#define CSE_GL_ORACLE_LOAD(name, type) \
    gl::name = reinterpret_cast<PFNGL##type##PROC>(SDL_GL_GetProcAddress("gl" #name)); \
    if (!gl::name) { \
        Fail("The OpenGL oracle has no gl" #name); \
    }
    CSE_GL_ORACLE_FUNCTIONS(CSE_GL_ORACLE_LOAD)
#undef CSE_GL_ORACLE_LOAD
    std::printf("GL oracle: %s, OpenGL %s\n", reinterpret_cast<const char*>(glGetString(GL_RENDERER)),
        reinterpret_cast<const char*>(glGetString(GL_VERSION)));
    std::fflush(stdout);
}

}
}
}

// The fixtures keep the usual spelling.
#define glGenFramebuffersEXT ::cse::render::fixture::gl::GenFramebuffersEXT
#define glBindFramebufferEXT ::cse::render::fixture::gl::BindFramebufferEXT
#define glDeleteFramebuffersEXT ::cse::render::fixture::gl::DeleteFramebuffersEXT
#define glCheckFramebufferStatusEXT ::cse::render::fixture::gl::CheckFramebufferStatusEXT
#define glFramebufferRenderbufferEXT ::cse::render::fixture::gl::FramebufferRenderbufferEXT
#define glGenRenderbuffersEXT ::cse::render::fixture::gl::GenRenderbuffersEXT
#define glBindRenderbufferEXT ::cse::render::fixture::gl::BindRenderbufferEXT
#define glDeleteRenderbuffersEXT ::cse::render::fixture::gl::DeleteRenderbuffersEXT
#define glRenderbufferStorageEXT ::cse::render::fixture::gl::RenderbufferStorageEXT
#define glCreateShader ::cse::render::fixture::gl::CreateShader
#define glShaderSource ::cse::render::fixture::gl::ShaderSource
#define glCompileShader ::cse::render::fixture::gl::CompileShader
#define glGetShaderiv ::cse::render::fixture::gl::GetShaderiv
#define glGetShaderInfoLog ::cse::render::fixture::gl::GetShaderInfoLog
#define glDeleteShader ::cse::render::fixture::gl::DeleteShader
#define glCreateProgram ::cse::render::fixture::gl::CreateProgram
#define glAttachShader ::cse::render::fixture::gl::AttachShader
#define glLinkProgram ::cse::render::fixture::gl::LinkProgram
#define glGetProgramiv ::cse::render::fixture::gl::GetProgramiv
#define glUseProgram ::cse::render::fixture::gl::UseProgram
#define glDeleteProgram ::cse::render::fixture::gl::DeleteProgram
#define glGetUniformLocation ::cse::render::fixture::gl::GetUniformLocation
#define glUniform1i ::cse::render::fixture::gl::Uniform1i
#define glUniform1f ::cse::render::fixture::gl::Uniform1f
#define glUniform2f ::cse::render::fixture::gl::Uniform2f
#define glUniform3fv ::cse::render::fixture::gl::Uniform3fv
#define glUniform4fv ::cse::render::fixture::gl::Uniform4fv
#define glGetAttribLocation ::cse::render::fixture::gl::GetAttribLocation
#define glEnableVertexAttribArray ::cse::render::fixture::gl::EnableVertexAttribArray
#define glDisableVertexAttribArray ::cse::render::fixture::gl::DisableVertexAttribArray
#define glVertexAttribPointer ::cse::render::fixture::gl::VertexAttribPointer
