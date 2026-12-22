#pragma once

#include "native/legacy_dispatch.h"
#include <SDL3/SDL_opengl.h>
#include <type_traits>

// The engine supplies these exact slots; this fixture starts without a GL loader.
#define CORE_SLOTS(X) \
    X(AlphaFunc) X(Begin) X(BlendFunc) X(Clear) X(ClearColor) X(Color3f) X(Color4f) \
    X(Color4ub) X(Color4ubv) X(CullFace) X(DepthFunc) X(DepthMask) X(DepthRange) X(Disable) \
    X(Enable) X(End) X(Finish) X(Fogf) X(Fogfv) X(Fogi) X(Frustum) X(GetFloatv) X(GetIntegerv) \
    X(GetString) X(Hint) X(IsEnabled) X(LoadIdentity) X(MatrixMode) X(Ortho) X(PopMatrix) \
    X(PushMatrix) X(Rotatef) X(Scalef) X(ShadeModel) X(TexCoord2f) X(TexEnvf) X(TexEnvi) \
    X(TexParameterf) X(Translatef) X(Vertex2f) X(Vertex3f) X(Vertex3fv) X(Viewport)
#define DEFINE_SLOT(name) decltype(&gl##name) qgl##name = nullptr;
CORE_SLOTS(DEFINE_SLOT)
#undef DEFINE_SLOT
#define CHECK_SIGNATURE(name) \
    static_assert(std::is_same<decltype(&CseRender##name), decltype(&gl##name)>::value, "GL ABI: " #name);
CORE_SLOTS(CHECK_SIGNATURE)
#undef CHECK_SIGNATURE
void (APIENTRY* qglSelectTextureSGIS)(GLenum) = nullptr;
void (APIENTRY* qglMTexCoord2fSGIS)(GLenum, GLfloat, GLfloat) = nullptr;

#include "../render_dispatch/t2b_slots.inc"
#define NATIVE_SLOTS(X) X(ReadPixels) X(ReadBuffer) X(DrawBuffer) X(PolygonMode) X(FrontFace) \
    X(ClearDepth) X(ClearStencil) X(ColorMask) X(LoadMatrixf) X(MultMatrixf)
#define NATIVE_DEFINE_SLOT(name) decltype(&gl##name) qgl##name = nullptr;
NATIVE_SLOTS(NATIVE_DEFINE_SLOT)
#undef NATIVE_DEFINE_SLOT
#define NATIVE_CHECK_SIGNATURE(name) \
    static_assert(std::is_same<decltype(&CseRender##name), decltype(&gl##name)>::value, "Native GL ABI: " #name);
NATIVE_SLOTS(NATIVE_CHECK_SIGNATURE)
#undef NATIVE_CHECK_SIGNATURE
