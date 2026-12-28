#include "vgui_background_blur_gl.h"
#include "../public/vgui_glass_optics.h"
#include "../public/vgui_smoked_glass.h"
#include "gl_effect_state.h"
#include "vgui_backdrop_regions.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>
#include <SDL3/SDL_opengl_glext.h>
#include <array>
#include <cstdint>
#include <iterator>
#include <string>
#include <vector>

namespace cse {
namespace ui {
namespace {
constexpr int Downsample = 4;
constexpr int GradientStrips = 32;
constexpr int SceneTarget = 0;
constexpr int BlurTarget = 1;
constexpr int ScratchTarget = 2;
// The second blur level, GlassCoarseScale times smaller than the first, for the frosted face and the measurement.
constexpr int CoarseTarget = 3;
constexpr int CoarseScratchTarget = 4;
constexpr std::size_t TargetCount = 5;
constexpr int SharpUnit = 0;
constexpr int CoarseUnit = 1;
constexpr GLsizei InfoLogSize = 2048;

int Reduced(int size, int factor) {
    return (size + factor - 1) / factor;
}

// The glass composite program. It mirrors glass.metal, glass.hlsl and shared/glass_optics.h under
// render/native/shaders, and the functions in vgui_glass_optics.h (ported from rust-glass, MIT; see
// LICENSES/MIT.txt). The constants are defined from the header when the program is built. Texture rows run
// bottom-up, as in the fixed-function composite.
constexpr char GlassCommonSource[] = R"(
uniform vec4 glassRect;
uniform vec4 glassShape;
uniform vec4 glassOptics;
uniform vec4 glassTone;
uniform vec4 glassFade;
varying vec2 screen;
varying vec2 backdrop;

vec2 GlassUv(vec2 p) {
    vec2 surface = max(glassShape.zw, vec2(1.0));
    return vec2(p.x / surface.x, 1.0 - p.y / surface.y);
}
)";

constexpr char GlassVertexSource[] = R"(
uniform sampler2D coarse;

void main() {
    gl_Position = gl_ModelViewProjectionMatrix * gl_Vertex;
    screen = gl_Vertex.xy;
    float mean = 0.0;
    float square = 0.0;
    for (int y = 0; y < GLASS_MEASURE_GRID; ++y) {
        for (int x = 0; x < GLASS_MEASURE_GRID; ++x) {
            vec2 cell = (vec2(float(x), float(y)) + 0.5) / float(GLASS_MEASURE_GRID);
            float luma = dot(texture2DLod(coarse, GlassUv(glassRect.xy + glassRect.zw * cell), 0.0).rgb, GLASS_LUMA);
            mean += luma;
            square += luma * luma;
        }
    }
    float count = float(GLASS_MEASURE_GRID * GLASS_MEASURE_GRID);
    mean /= count;
    backdrop = vec2(mean, sqrt(max(square / count - mean * mean, 0.0)));
}
)";

constexpr char GlassFragmentSource[] = R"(
uniform sampler2D sharp;
uniform sampler2D coarse;

// GlassSquircle: x = signed distance, yz = outward normal.
vec3 GlassSquircle(vec2 p, vec2 halfSize, float radius, float power) {
    float r = max(min(radius, min(halfSize.x, halfSize.y)), 1.0e-3);
    vec2 s = vec2(p.x >= 0.0 ? 1.0 : -1.0, p.y >= 0.0 ? 1.0 : -1.0);
    vec2 q = abs(p) - (halfSize - r);
    if (q.x > 0.0 && q.y > 0.0) {
        vec2 u = q / r;
        float l = pow(pow(u.x, power) + pow(u.y, power), 1.0 / power);
        float k = pow(l, 1.0 - power);
        vec2 g = vec2(pow(u.x, power - 1.0), pow(u.y, power - 1.0)) * k / r;
        float gl = max(length(g), 1.0e-5);
        return vec3((l - 1.0) / gl, s * g / gl);
    }
    vec2 e = q - r;
    if (e.x > e.y) {
        return vec3(e.x, s.x, 0.0);
    }
    return vec3(e.y, 0.0, s.y);
}

// GlassBend
float GlassBend(float face) {
    float rim = 1.0 - clamp(face, 0.0, 1.0);
    return 1.0 - sqrt(max(0.0, 1.0 - rim * rim));
}

void main() {
    vec2 p = screen;
    vec2 halfSize = glassRect.zw * 0.5;
    vec3 field = GlassSquircle(p - (glassRect.xy + halfSize), halfSize, glassShape.x, glassShape.y);
    float coverage = clamp(0.5 - field.x / max(fwidth(field.x), 1.0e-3), 0.0, 1.0);
    if (coverage <= 0.0) {
        discard;
    }
    // BackdropOpacity
    float position = clamp((p.y - glassRect.y) / max(glassRect.w, 1.0), 0.0, 1.0);
    float alpha = coverage * mix(glassFade.x, glassFade.y, position * position * (3.0 - 2.0 * position));
    float tint = glassTone.x;
    float ceiling = glassTone.y;
    vec3 rgb;
    if (glassTone.w < 0.5) {
        rgb = texture2D(sharp, GlassUv(p)).rgb * tint;
        if (ceiling > 0.0) {
            rgb = min(rgb, vec3(ceiling));
        }
        gl_FragColor = vec4(rgb, alpha);
        return;
    }
    float depth = max(-field.x, 0.0);
    float face = clamp(depth / max(glassOptics.x, 1.0e-3), 0.0, 1.0);
    vec2 normal = field.yz;
    vec2 inward = -normal * (GlassBend(face) * glassOptics.y);
    float dispersion = glassOptics.z;
    vec3 refracted = vec3(
        texture2D(sharp, GlassUv(p + inward * (1.0 + dispersion))).r,
        texture2D(sharp, GlassUv(p + inward)).g,
        texture2D(sharp, GlassUv(p + inward * (1.0 - dispersion))).b);
    vec3 frosted = texture2D(coarse, GlassUv(p)).rgb;
    vec3 blended = mix(refracted, frosted, glassTone.z * face);
    // GlassVibrancy
    vec3 backdropColor = max(mix(vec3(dot(blended, GLASS_LUMA)), blended, GLASS_VIBRANCY), 0.0);
    // GlassExposureFor and GlassFace
    vec3 faceColor = backdropColor * tint;
    if (ceiling > 0.0) {
        float spread = GLASS_EXPOSURE_SPREAD * backdrop.y;
        float bright = max(backdrop.x + spread, GLASS_MINIMUM_BRIGHTNESS);
        float gain = min(tint, ceiling / bright);
        float slope = clamp(ceiling * (1.0 - GLASS_SHADOW_SHARE) / max(2.0 * spread, GLASS_MINIMUM_BRIGHTNESS),
            gain, tint);
        // The exposure maps luminance; the colour is scaled as a whole, with no channel past the ceiling, so
        // clipping never shifts its hue.
        float luma = max(dot(backdropColor, GLASS_LUMA), GLASS_MINIMUM_BRIGHTNESS);
        float target = clamp(min(luma * tint, ceiling + (luma - bright) * slope), 0.0, ceiling);
        float peak = max(max(backdropColor.r, backdropColor.g), max(backdropColor.b, GLASS_MINIMUM_BRIGHTNESS));
        faceColor = backdropColor * min(target / luma, ceiling / peak);
    }
    float edgeCeiling = ceiling > 0.0 ? max(GLASS_EDGE_CEILING, ceiling) : 1.0;
    vec3 edgeColor = min(backdropColor * min(1.0, tint * GLASS_EDGE_GAIN), vec3(edgeCeiling));
    float band = 1.0 - face;
    rgb = mix(faceColor, edgeColor, band);
    // GlassRimScale
    float rimScale = mix(GLASS_RIM_DARK_SCALE, GLASS_RIM_BRIGHT_SCALE,
        clamp(backdrop.x / GLASS_RIM_BRIGHT_MEAN, 0.0, 1.0));
    float facing = dot(normal, normalize(GLASS_LIGHT));
    float rim = glassOptics.w * rimScale * exp(-depth / max(glassFade.z, 1.0e-3)) *
        (GLASS_RIM_AMBIENT + (1.0 - GLASS_RIM_AMBIENT) * max(facing, 0.0) + GLASS_RIM_BACK_GLINT * max(-facing, 0.0));
    rgb = min(rgb + GLASS_RIM_COLOR * rim, vec3(1.0));
    gl_FragColor = vec4(rgb, alpha);
}
)";

std::string GlslFloat(float value) {
    std::string text = std::to_string(value);
    return text.find('.') == std::string::npos ? text + ".0" : text;
}

std::string GlassDefinitions() {
    constexpr float MaximumChannel = 255.0f;
    const auto define = [](const char* name, const std::string& value) {
        return std::string("#define ") + name + " " + value + "\n";
    };
    return std::string("#version 120\n") +
        define("GLASS_MEASURE_GRID", std::to_string(GlassMeasureGrid)) +
        define("GLASS_LUMA", "vec3(" + GlslFloat(GlassLumaRed) + ", " + GlslFloat(GlassLumaGreen) + ", " +
            GlslFloat(GlassLumaBlue) + ")") +
        define("GLASS_EDGE_GAIN", GlslFloat(GlassEdgeGain)) +
        define("GLASS_EDGE_CEILING", GlslFloat(GlassEdgeCeiling)) +
        define("GLASS_EXPOSURE_SPREAD", GlslFloat(GlassExposureSpread)) +
        define("GLASS_MINIMUM_BRIGHTNESS", GlslFloat(MinimumGlassBrightness)) +
        define("GLASS_SHADOW_SHARE", GlslFloat(GlassShadowShare)) +
        define("GLASS_VIBRANCY", GlslFloat(GlassVibrancy)) +
        define("GLASS_LIGHT", "vec2(" + GlslFloat(GlassLightX) + ", " + GlslFloat(GlassLightY) + ")") +
        define("GLASS_RIM_AMBIENT", GlslFloat(GlassRimAmbient)) +
        define("GLASS_RIM_BACK_GLINT", GlslFloat(GlassRimBackGlint)) +
        define("GLASS_RIM_DARK_SCALE", GlslFloat(GlassRimDarkScale)) +
        define("GLASS_RIM_BRIGHT_SCALE", GlslFloat(GlassRimBrightScale)) +
        define("GLASS_RIM_BRIGHT_MEAN", GlslFloat(GlassRimBrightMean)) +
        define("GLASS_RIM_COLOR", "vec3(" + GlslFloat(Text.r / MaximumChannel) + ", " +
            GlslFloat(Text.g / MaximumChannel) + ", " + GlslFloat(Text.b / MaximumChannel) + ")");
}

struct ShaderFunctions {
    PFNGLCREATESHADERPROC createShader = nullptr;
    PFNGLSHADERSOURCEPROC shaderSource = nullptr;
    PFNGLCOMPILESHADERPROC compileShader = nullptr;
    PFNGLGETSHADERIVPROC getShader = nullptr;
    PFNGLGETSHADERINFOLOGPROC shaderInfoLog = nullptr;
    PFNGLDELETESHADERPROC deleteShader = nullptr;
    PFNGLCREATEPROGRAMPROC createProgram = nullptr;
    PFNGLATTACHSHADERPROC attachShader = nullptr;
    PFNGLLINKPROGRAMPROC linkProgram = nullptr;
    PFNGLGETPROGRAMIVPROC getProgram = nullptr;
    PFNGLGETPROGRAMINFOLOGPROC programInfoLog = nullptr;
    PFNGLDELETEPROGRAMPROC deleteProgram = nullptr;
    PFNGLGETUNIFORMLOCATIONPROC uniformLocation = nullptr;
    PFNGLUNIFORM1IPROC uniform1i = nullptr;
    PFNGLUNIFORM4FPROC uniform4f = nullptr;
};

template<typename Function>
void Load(Function& function, const char* name) {
    function = reinterpret_cast<Function>(SDL_GL_GetProcAddress(name));
}

bool LoadShaderFunctions(ShaderFunctions& functions) {
    Load(functions.createShader, "glCreateShader");
    Load(functions.shaderSource, "glShaderSource");
    Load(functions.compileShader, "glCompileShader");
    Load(functions.getShader, "glGetShaderiv");
    Load(functions.shaderInfoLog, "glGetShaderInfoLog");
    Load(functions.deleteShader, "glDeleteShader");
    Load(functions.createProgram, "glCreateProgram");
    Load(functions.attachShader, "glAttachShader");
    Load(functions.linkProgram, "glLinkProgram");
    Load(functions.getProgram, "glGetProgramiv");
    Load(functions.programInfoLog, "glGetProgramInfoLog");
    Load(functions.deleteProgram, "glDeleteProgram");
    Load(functions.uniformLocation, "glGetUniformLocation");
    Load(functions.uniform1i, "glUniform1i");
    Load(functions.uniform4f, "glUniform4f");
    return functions.createShader && functions.shaderSource && functions.compileShader && functions.getShader &&
        functions.shaderInfoLog && functions.deleteShader && functions.createProgram && functions.attachShader &&
        functions.linkProgram && functions.getProgram && functions.programInfoLog && functions.deleteProgram &&
        functions.uniformLocation && functions.uniform1i && functions.uniform4f;
}

enum GlassUniform {
    RectUniform,
    ShapeUniform,
    OpticsUniform,
    ToneUniform,
    FadeUniform,
    GlassUniformCount
};

constexpr std::array<const char*, GlassUniformCount> GlassUniformNames{
    "glassRect", "glassShape", "glassOptics", "glassTone", "glassFade"};

// Where the caller draws.
struct CallerTarget {
    GLint framebuffer = 0;
    GLint buffer = 0;
};

CallerTarget CurrentTarget() {
    CallerTarget target;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &target.framebuffer);
    glGetIntegerv(GL_DRAW_BUFFER, &target.buffer);
    return target;
}

// The texture is multiplied by the current color, and its own alpha is ignored.
void TakeAlphaFromColor() {
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_COMBINE);
    glTexEnvi(GL_TEXTURE_ENV, GL_COMBINE_RGB, GL_MODULATE);
    glTexEnvi(GL_TEXTURE_ENV, GL_SOURCE0_RGB, GL_TEXTURE);
    glTexEnvi(GL_TEXTURE_ENV, GL_SOURCE1_RGB, GL_PRIMARY_COLOR);
    glTexEnvi(GL_TEXTURE_ENV, GL_OPERAND0_RGB, GL_SRC_COLOR);
    glTexEnvi(GL_TEXTURE_ENV, GL_OPERAND1_RGB, GL_SRC_COLOR);
    glTexEnvi(GL_TEXTURE_ENV, GL_RGB_SCALE, 1);
    glTexEnvi(GL_TEXTURE_ENV, GL_COMBINE_ALPHA, GL_REPLACE);
    glTexEnvi(GL_TEXTURE_ENV, GL_SOURCE0_ALPHA, GL_PRIMARY_COLOR);
    glTexEnvi(GL_TEXTURE_ENV, GL_OPERAND0_ALPHA, GL_SRC_ALPHA);
    glTexEnvi(GL_TEXTURE_ENV, GL_ALPHA_SCALE, 1);
}
} // namespace

using render::gl_effect::Quad;
using render::gl_effect::StateGuard;

struct BackgroundBlur::Impl {
    render::gl_effect::Functions gl;
    std::array<GLuint, TargetCount> textures{};
    std::array<GLuint, TargetCount> framebuffers{};
    int width = 0;
    int height = 0;
    int originX = 0;
    int originY = 0;
    // Whether a panel was drawn since the last frame's capture.
    bool requested = false;
    // Whether panels requested this frame's capture. It outlasts that capture, so that the frame can be captured again.
    bool frameRequested = false;
    // Whether a capture has taken this frame's request.
    bool frameStarted = false;
    bool captured = false;
    bool attempted = false;
    bool supported = false;
    // The scratch target holds the clamped, darkened blur once filtering has finished with it.
    bool clamped = false;
    float clampedTint = 0.0f;
    float clampedCeiling = 0.0f;
    ShaderFunctions shaders;
    GLuint program = 0;
    std::array<GLint, GlassUniformCount> locations{};
    bool programAttempted = false;

    int SmallWidth() const {
        return Reduced(width, Downsample);
    }

    int SmallHeight() const {
        return Reduced(height, Downsample);
    }

    int CoarseWidth() const {
        return Reduced(SmallWidth(), GlassCoarseScale);
    }

    int CoarseHeight() const {
        return Reduced(SmallHeight(), GlassCoarseScale);
    }

    GLuint CompileShader(GLenum kind, const std::string& source) {
        const GLuint shader = shaders.createShader(kind);
        const char* text = source.c_str();
        shaders.shaderSource(shader, 1, &text, nullptr);
        shaders.compileShader(shader);
        GLint compiled = GL_FALSE;
        shaders.getShader(shader, GL_COMPILE_STATUS, &compiled);
        if (compiled != GL_TRUE) {
            std::array<GLchar, InfoLogSize> log{};
            shaders.shaderInfoLog(shader, InfoLogSize, nullptr, log.data());
            SDL_Log("Smoked glass %s shader failed to compile: %s", kind == GL_VERTEX_SHADER ? "vertex" : "fragment",
                log.data());
            shaders.deleteShader(shader);
            return 0;
        }
        return shader;
    }

    // Builds the glass program once per context. Without it every surface keeps the fixed-function composite.
    bool GlassProgram() {
        if (programAttempted) {
            return program != 0;
        }
        programAttempted = true;
        if (!LoadShaderFunctions(shaders)) {
            return false;
        }
        const std::string header = GlassDefinitions() + GlassCommonSource;
        const GLuint vertex = CompileShader(GL_VERTEX_SHADER, header + GlassVertexSource);
        if (!vertex) {
            return false;
        }
        const GLuint fragment = CompileShader(GL_FRAGMENT_SHADER, header + GlassFragmentSource);
        if (!fragment) {
            shaders.deleteShader(vertex);
            return false;
        }
        const GLuint built = shaders.createProgram();
        shaders.attachShader(built, vertex);
        shaders.attachShader(built, fragment);
        shaders.linkProgram(built);
        // The program keeps the attached shaders alive; deleting them here frees them with the program.
        shaders.deleteShader(vertex);
        shaders.deleteShader(fragment);
        GLint linked = GL_FALSE;
        shaders.getProgram(built, GL_LINK_STATUS, &linked);
        if (linked != GL_TRUE) {
            std::array<GLchar, InfoLogSize> log{};
            shaders.programInfoLog(built, InfoLogSize, nullptr, log.data());
            SDL_Log("Smoked glass program failed to link: %s", log.data());
            shaders.deleteProgram(built);
            return false;
        }
        for (int uniform = 0; uniform < GlassUniformCount; ++uniform) {
            locations[uniform] = shaders.uniformLocation(built, GlassUniformNames[uniform]);
        }
        gl.useProgram(built);
        shaders.uniform1i(shaders.uniformLocation(built, "sharp"), SharpUnit);
        shaders.uniform1i(shaders.uniformLocation(built, "coarse"), CoarseUnit);
        gl.useProgram(0);
        program = built;
        return true;
    }

    void ReleaseProgram() {
        if (program && shaders.deleteProgram) {
            shaders.deleteProgram(program);
        }
        program = 0;
        programAttempted = false;
    }

    void ReleaseTargets() {
        if (gl.deleteFramebuffers) {
            gl.deleteFramebuffers(static_cast<GLsizei>(framebuffers.size()), framebuffers.data());
        }
        glDeleteTextures(static_cast<GLsizei>(textures.size()), textures.data());
        textures.fill(0);
        framebuffers.fill(0);
        width = 0;
        height = 0;
        captured = false;
        clamped = false;
    }

    bool Allocate(int newWidth, int newHeight) {
        if (newWidth == width && newHeight == height) {
            return true;
        }
        ReleaseTargets();
        GLint maximumSize = 0;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maximumSize);
        if (newWidth > maximumSize || newHeight > maximumSize) {
            return false;
        }
        glGenTextures(static_cast<GLsizei>(textures.size()), textures.data());
        gl.genFramebuffers(static_cast<GLsizei>(framebuffers.size()), framebuffers.data());
        const int smallWidth = Reduced(newWidth, Downsample);
        const int smallHeight = Reduced(newHeight, Downsample);
        for (std::size_t target = 0; target < textures.size(); ++target) {
            const bool coarse = target == CoarseTarget || target == CoarseScratchTarget;
            int targetWidth = target == SceneTarget ? newWidth : smallWidth;
            int targetHeight = target == SceneTarget ? newHeight : smallHeight;
            if (coarse) {
                targetWidth = Reduced(smallWidth, GlassCoarseScale);
                targetHeight = Reduced(smallHeight, GlassCoarseScale);
            }
            glBindTexture(GL_TEXTURE_2D, textures[target]);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, targetWidth, targetHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            gl.bindFramebuffer(GL_FRAMEBUFFER, framebuffers[target]);
            gl.framebufferTexture(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[target], 0);
            if (!textures[target] || !framebuffers[target] ||
                gl.checkFramebuffer(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
                ReleaseTargets();
                return false;
            }
        }
        width = newWidth;
        height = newHeight;
        return true;
    }

    void Filter(int source, int destination, bool horizontal, int levelWidth, int levelHeight) {
        gl.bindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffers[destination]);
        glDrawBuffer(GL_COLOR_ATTACHMENT0);
        glViewport(0, 0, levelWidth, levelHeight);
        glClearColor(0, 0, 0, 0);
        glClear(GL_COLOR_BUFFER_BIT);
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, textures[source]);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
        // Normalized nine-tap Gaussian, paired into five bilinear texture samples.
        constexpr float Weights[] = {0.2270270270f, 0.3162162162f, 0.3162162162f, 0.0702702703f, 0.0702702703f};
        constexpr float Offsets[] = {0.0f, 1.3846153846f, -1.3846153846f, 3.2307692308f, -3.2307692308f};
        // Widen the sample footprint slightly without adding filtering passes.
        constexpr float BlurRadiusScale = 1.15f;
        for (std::size_t tap = 0; tap < std::size(Weights); ++tap) {
            const float offsetX = horizontal ? Offsets[tap] * BlurRadiusScale / levelWidth : 0.0f;
            const float offsetY = horizontal ? 0.0f : Offsets[tap] * BlurRadiusScale / levelHeight;
            glColor4f(Weights[tap], Weights[tap], Weights[tap], Weights[tap]);
            Quad(-1, -1, 1, 1, offsetX, offsetY, 1 + offsetX, 1 + offsetY);
        }
    }

    // Copies parts of the caller's framebuffer into the scene target. The regions count from the top left corner of the
    // captured rectangle, whose bottom left corner is x, y. Copies keep their size, because multisampled sources cannot
    // be scaled during resolve.
    void CopyScene(const CallerTarget& source, const BackdropRect* regions, std::size_t count, int x, int y) {
        gl.bindFramebuffer(GL_READ_FRAMEBUFFER, source.framebuffer);
        GLint sourceReadBuffer = 0;
        glGetIntegerv(GL_READ_BUFFER, &sourceReadBuffer);
        glReadBuffer(source.buffer);
        gl.bindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffers[SceneTarget]);
        glDrawBuffer(GL_COLOR_ATTACHMENT0);
        for (std::size_t index = 0; index < count; ++index) {
            const BackdropRect& region = regions[index];
            const int right = region.x + region.width;
            const int top = height - region.y;
            const int bottom = top - region.height;
            gl.blitFramebuffer(x + region.x, y + bottom, x + right, y + top, region.x, bottom, right, top,
                GL_COLOR_BUFFER_BIT, GL_NEAREST);
        }
        glReadBuffer(sourceReadBuffer);
    }

    // A solid rectangle in the scene target, counted from its top left corner.
    void FillScene(const BackdropRect& area) {
        const float left = 2.0f * area.x / width - 1.0f;
        const float right = 2.0f * (area.x + area.width) / width - 1.0f;
        const float top = 1.0f - 2.0f * area.y / height;
        const float bottom = 1.0f - 2.0f * (area.y + area.height) / height;
        Quad(left, bottom, right, top, 0, 0, 1, 1);
    }

    // Smooths the copied regions of the scene target, which reads what surrounds them too. The blur target holds the
    // steps between, because FilterScene fills it again.
    void SmoothRegions(const std::vector<BackdropRect>& regions) {
        // About as wide as the Gaussian of the GPU renderers.
        constexpr int Passes = 3;
        // One sample reads two by two pixels, but a texel stands for about four by four. Samples one pixel apart weigh
        // every pixel the same, wherever they fall between pixels, so that thin text does not break up.
        constexpr int Samples = Downsample * Downsample;
        constexpr float FirstSample = -0.5f * static_cast<float>(Downsample - 1);
        const int smallWidth = SmallWidth();
        const int smallHeight = SmallHeight();
        gl.bindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffers[BlurTarget]);
        glDrawBuffer(GL_COLOR_ATTACHMENT0);
        glViewport(0, 0, smallWidth, smallHeight);
        glClearColor(0, 0, 0, 0);
        glClear(GL_COLOR_BUFFER_BIT);
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, textures[SceneTarget]);
        TakeAlphaFromColor();
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        for (int sample = 0; sample < Samples; ++sample) {
            const float x = (FirstSample + static_cast<float>(sample % Downsample)) / width;
            const float y = (FirstSample + static_cast<float>(sample / Downsample)) / height;
            // Leaves the average of the samples so far.
            glColor4f(1.0f, 1.0f, 1.0f, 1.0f / static_cast<float>(sample + 1));
            Quad(-1, -1, 1, 1, x, y, 1 + x, 1 + y);
        }
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
        for (int pass = 0; pass < Passes; ++pass) {
            Filter(BlurTarget, ScratchTarget, true, smallWidth, smallHeight);
            Filter(ScratchTarget, BlurTarget, false, smallWidth, smallHeight);
        }
        gl.bindFramebuffer(GL_READ_FRAMEBUFFER, framebuffers[BlurTarget]);
        glReadBuffer(GL_COLOR_ATTACHMENT0);
        gl.bindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffers[SceneTarget]);
        glDrawBuffer(GL_COLOR_ATTACHMENT0);
        glEnable(GL_SCISSOR_TEST);
        for (const BackdropRect& region : regions) {
            glScissor(region.x, height - region.y - region.height, region.width, region.height);
            gl.blitFramebuffer(0, 0, smallWidth, smallHeight, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_LINEAR);
        }
        glDisable(GL_SCISSOR_TEST);
    }

    // Raises the contrast of the copied regions about CoveredPivot, and draws the edge that covered surfaces get.
    void EmphasizeSurfaces(const std::vector<BackdropRect>& regions, const BackdropRect* surfaces, std::size_t count,
        int screenWidth, int screenHeight) {
        constexpr float Offset = CoveredPivot * (CoveredContrast - 1.0f) / CoveredContrast;
        constexpr float Double = 2.0f;
        gl.bindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffers[SceneTarget]);
        glDrawBuffer(GL_COLOR_ATTACHMENT0);
        glViewport(0, 0, width, height);
        glDisable(GL_TEXTURE_2D);
        glEnable(GL_BLEND);
        for (const BackdropRect& region : regions) {
            gl.blendEquation(GL_FUNC_REVERSE_SUBTRACT);
            glBlendFunc(GL_ONE, GL_ONE);
            glColor4f(Offset, Offset, Offset, 0.0f);
            FillScene(region);
            // Adds a share of the target to itself, which at most doubles it at a time.
            gl.blendEquation(GL_FUNC_ADD);
            glBlendFunc(GL_DST_COLOR, GL_ONE);
            for (float gain = CoveredContrast; gain > 1.0f; gain /= Double) {
                const float share = (std::min)(gain, Double) - 1.0f;
                glColor4f(share, share, share, 0.0f);
                FillScene(region);
            }
        }
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glColor4ub(static_cast<GLubyte>(CoveredEdge.r), static_cast<GLubyte>(CoveredEdge.g),
            static_cast<GLubyte>(CoveredEdge.b), static_cast<GLubyte>(CoveredEdge.a));
        for (std::size_t index = 0; index < count; ++index) {
            for (const BackdropRect& edge : EdgesInside(surfaces[index], screenWidth, screenHeight, width, height,
                CoveredEdgeWidth)) {
                if (edge.width > 0 && edge.height > 0) {
                    FillScene(edge);
                }
            }
        }
        glEnable(GL_TEXTURE_2D);
        glDisable(GL_BLEND);
    }

    // Reduces the scene target into the blur target and filters both levels.
    void FilterScene() {
        gl.bindFramebuffer(GL_READ_FRAMEBUFFER, framebuffers[SceneTarget]);
        glReadBuffer(GL_COLOR_ATTACHMENT0);
        gl.bindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffers[BlurTarget]);
        glDrawBuffer(GL_COLOR_ATTACHMENT0);
        const int smallWidth = SmallWidth();
        const int smallHeight = SmallHeight();
        gl.blitFramebuffer(0, 0, width, height, 0, 0, smallWidth, smallHeight, GL_COLOR_BUFFER_BIT, GL_LINEAR);
        Filter(BlurTarget, ScratchTarget, true, smallWidth, smallHeight);
        Filter(ScratchTarget, BlurTarget, false, smallWidth, smallHeight);
        // The coarse level continues from the filtered sharp level, so it is blurred twice over a larger footprint.
        const int coarseWidth = CoarseWidth();
        const int coarseHeight = CoarseHeight();
        gl.bindFramebuffer(GL_READ_FRAMEBUFFER, framebuffers[BlurTarget]);
        glReadBuffer(GL_COLOR_ATTACHMENT0);
        gl.bindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffers[CoarseTarget]);
        glDrawBuffer(GL_COLOR_ATTACHMENT0);
        gl.blitFramebuffer(0, 0, smallWidth, smallHeight, 0, 0, coarseWidth, coarseHeight, GL_COLOR_BUFFER_BIT,
            GL_LINEAR);
        Filter(CoarseTarget, CoarseScratchTarget, true, coarseWidth, coarseHeight);
        Filter(CoarseScratchTarget, CoarseTarget, false, coarseWidth, coarseHeight);
        // Filtering has overwritten the scratch target, and with it the clamped image.
        clamped = false;
    }

    // Fixed-function GL cannot clamp in the composite, so darken once into scratch and take a per-channel
    // minimum there. Every panel drawn with the same tint and ceiling in this frame reuses the result.
    void Clamp(float tint, float ceiling) {
        if (clamped && clampedTint == tint && clampedCeiling == ceiling) {
            return;
        }
        StateGuard saved(gl);
        gl.bindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffers[ScratchTarget]);
        glDrawBuffer(GL_COLOR_ATTACHMENT0);
        glViewport(0, 0, SmallWidth(), SmallHeight());
        glDisable(GL_BLEND);
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, textures[BlurTarget]);
        glColor4f(tint, tint, tint, 1.0f);
        Quad(-1, -1, 1, 1, 0, 0, 1, 1);
        glDisable(GL_TEXTURE_2D);
        glEnable(GL_BLEND);
        gl.blendEquation(GL_MIN);
        glColor4f(ceiling, ceiling, ceiling, 1.0f);
        Quad(-1, -1, 1, 1, 0, 0, 1, 1);
        clamped = true;
        clampedTint = tint;
        clampedCeiling = ceiling;
    }
};

BackgroundBlur::BackgroundBlur() : impl_(std::make_unique<Impl>()) {}
BackgroundBlur::~BackgroundBlur() = default;

void BackgroundBlur::BeginFrame() {
    impl_->captured = false;
    impl_->clamped = false;
    impl_->frameRequested = impl_->requested;
    impl_->frameStarted = false;
}

bool BackgroundBlur::Capture(int x, int y, int width, int height) {
    Impl& state = *impl_;
    state.captured = false;
    state.frameRequested = state.requested;
    state.frameStarted = true;
    state.requested = false;
    return state.frameRequested && CaptureScene(x, y, width, height);
}

bool BackgroundBlur::Recapture(int x, int y, int width, int height) {
    Impl& state = *impl_;
    if (!state.frameRequested) {
        return false;
    }
    if (!state.frameStarted) {
        // Nothing was captured before in this frame, so this capture answers the request.
        state.frameStarted = true;
        state.requested = false;
    }
    return CaptureScene(x, y, width, height);
}

bool BackgroundBlur::CaptureScene(int x, int y, int width, int height) {
    Impl& state = *impl_;
    state.captured = false;
    if (x < 0 || y < 0 || width <= 0 || height <= 0 || !SDL_GL_GetCurrentContext()) {
        return false;
    }
    if (!state.attempted) {
        state.attempted = true;
        state.supported = render::gl_effect::LoadFunctions(state.gl);
    }
    if (!state.supported) {
        return false;
    }
    const CallerTarget target = CurrentTarget();
    StateGuard saved(state.gl);
    if (!state.Allocate(width, height)) {
        return false;
    }
    const BackdropRect whole{0, 0, width, height};
    state.CopyScene(target, &whole, 1, x, y);
    state.FilterScene();
    state.originX = x;
    state.originY = y;
    state.captured = true;
    return true;
}

bool BackgroundBlur::CaptureSurfaces(const BackdropRect* surfaces, std::size_t count, int screenWidth,
    int screenHeight) {
    Impl& state = *impl_;
    if (!state.captured || !SDL_GL_GetCurrentContext()) {
        return false;
    }
    std::vector<BackdropRect> regions;
    for (std::size_t index = 0; index < count; ++index) {
        const BackdropRect& surface = surfaces[index];
        const PixelSpan columns = CapturedSpan(surface.x, surface.width, screenWidth, state.width);
        const PixelSpan rows = CapturedSpan(surface.y, surface.height, screenHeight, state.height);
        if (columns.begin < columns.end && rows.begin < rows.end) {
            regions.push_back({columns.begin, rows.begin, columns.end - columns.begin, rows.end - rows.begin});
        }
    }
    if (regions.empty()) {
        return true;
    }
    const CallerTarget target = CurrentTarget();
    StateGuard saved(state.gl);
    state.CopyScene(target, regions.data(), regions.size(), state.originX, state.originY);
    state.SmoothRegions(regions);
    state.EmphasizeSurfaces(regions, surfaces, count, screenWidth, screenHeight);
    state.FilterScene();
    return true;
}

bool BackgroundBlur::Draw(const BackdropRect& panel, const BackdropRect& clip, int screenWidth, int screenHeight,
    const BackdropStyle& style, float radius, float ceiling, const GlassMaterial* material) {
    Impl& state = *impl_;
    if (panel.width <= 0 || panel.height <= 0 || clip.width <= 0 || clip.height <= 0 ||
        screenWidth <= 0 || screenHeight <= 0) {
        return false;
    }
    state.requested = true;
    if (!state.captured) {
        return false;
    }
    using Coordinate = std::int64_t;
    const Coordinate left = (std::max)({Coordinate{0}, Coordinate{panel.x}, Coordinate{clip.x}});
    const Coordinate right = (std::min)({Coordinate{screenWidth}, Coordinate{panel.x} + panel.width,
        Coordinate{clip.x} + clip.width});
    const Coordinate top = (std::max)({Coordinate{0}, Coordinate{panel.y}, Coordinate{clip.y}});
    const Coordinate bottom = (std::min)({Coordinate{screenHeight}, Coordinate{panel.y} + panel.height,
        Coordinate{clip.y} + clip.height});
    if (left >= right || top >= bottom) {
        return true;
    }
    if (material) {
        // The guard spans the program build too: linking binds the new program, and the caller's comes back.
        StateGuard saved(state.gl);
        if (state.GlassProgram()) {
            glViewport(state.originX, state.originY, state.width, state.height);
            glMatrixMode(GL_PROJECTION);
            glOrtho(0, screenWidth, screenHeight, 0, -1, 1);
            glMatrixMode(GL_MODELVIEW);
            state.gl.activeTexture(GL_TEXTURE0 + CoarseUnit);
            glBindTexture(GL_TEXTURE_2D, state.textures[CoarseTarget]);
            state.gl.activeTexture(GL_TEXTURE0 + SharpUnit);
            glBindTexture(GL_TEXTURE_2D, state.textures[BlurTarget]);
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            state.gl.useProgram(state.program);
            const auto uniform = [&state](GlassUniform which, float x, float y, float z, float w) {
                state.shaders.uniform4f(state.locations[which], x, y, z, w);
            };
            const bool liquid = material->liquid;
            uniform(RectUniform, static_cast<float>(panel.x), static_cast<float>(panel.y),
                static_cast<float>(panel.width), static_cast<float>(panel.height));
            uniform(ShapeUniform, std::isfinite(radius) && radius > 0.0f ? radius : 0.0f, GlassCornerExponent,
                static_cast<float>(screenWidth), static_cast<float>(screenHeight));
            uniform(OpticsUniform, liquid ? material->bevel : 0.0f, liquid ? material->refraction : 0.0f,
                liquid ? material->dispersion : 0.0f, liquid ? material->rim : 0.0f);
            uniform(ToneUniform, 1.0f - UnitValue(style.darkness),
                std::isfinite(ceiling) && ceiling > 0.0f ? UnitValue(ceiling) : 0.0f,
                liquid ? UnitValue(material->frost) : 0.0f, liquid ? 1.0f : 0.0f);
            uniform(FadeUniform, UnitValue(style.opacityTop), UnitValue(style.opacityBottom),
                liquid ? material->rimWidth : 0.0f, 0.0f);
            glBegin(GL_QUADS);
            glVertex2f(static_cast<float>(left), static_cast<float>(top));
            glVertex2f(static_cast<float>(right), static_cast<float>(top));
            glVertex2f(static_cast<float>(right), static_cast<float>(bottom));
            glVertex2f(static_cast<float>(left), static_cast<float>(bottom));
            glEnd();
            return true;
        }
    }
    float tint = 1.0f - UnitValue(style.darkness);
    GLuint source = state.textures[BlurTarget];
    if (std::isfinite(ceiling) && ceiling > 0.0f && UnitValue(ceiling) < tint) {
        state.Clamp(tint, UnitValue(ceiling));
        source = state.textures[ScratchTarget];
        tint = 1.0f;
    }
    StateGuard saved(state.gl);
    glViewport(state.originX, state.originY, state.width, state.height);
    glMatrixMode(GL_PROJECTION);
    glOrtho(0, screenWidth, screenHeight, 0, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, source);
    // Framebuffer alpha is not coverage. Only the panel gradient controls composite opacity.
    TakeAlphaFromColor();
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    const float s0 = static_cast<float>(left) / screenWidth;
    const float s1 = static_cast<float>(right) / screenWidth;
    if (std::isfinite(radius) && radius > 0.0f) {
        glBegin(GL_QUADS);
        for (Coordinate row = top; row < bottom; ++row) {
            constexpr float PixelCenter = 0.5f;
            const float localY = static_cast<float>(row - panel.y) + PixelCenter;
            const float inset = RoundedInset(static_cast<float>(panel.width), static_cast<float>(panel.height),
                radius, localY);
            const float rowLeft = (std::max)(static_cast<float>(left), panel.x + inset);
            const float rowRight = (std::min)(static_cast<float>(right), panel.x + panel.width - inset);
            if (rowLeft >= rowRight) {
                continue;
            }
            glColor4f(tint, tint, tint, BackdropOpacity(style, localY / panel.height));
            const float y0 = static_cast<float>(row);
            const float y1 = y0 + 1.0f;
            glTexCoord2f(rowLeft / screenWidth, 1.0f - y0 / screenHeight);
            glVertex2f(rowLeft, y0);
            glTexCoord2f(rowRight / screenWidth, 1.0f - y0 / screenHeight);
            glVertex2f(rowRight, y0);
            glTexCoord2f(rowRight / screenWidth, 1.0f - y1 / screenHeight);
            glVertex2f(rowRight, y1);
            glTexCoord2f(rowLeft / screenWidth, 1.0f - y1 / screenHeight);
            glVertex2f(rowLeft, y1);
        }
        glEnd();
        return true;
    }
    glBegin(GL_QUAD_STRIP);
    for (int strip = 0; strip <= GradientStrips; ++strip) {
        const float y = static_cast<float>(top) + static_cast<float>(bottom - top) * strip / GradientStrips;
        const float position = (y - panel.y) / panel.height;
        glColor4f(tint, tint, tint, BackdropOpacity(style, position));
        glTexCoord2f(s0, 1.0f - y / screenHeight);
        glVertex2f(static_cast<float>(left), y);
        glTexCoord2f(s1, 1.0f - y / screenHeight);
        glVertex2f(static_cast<float>(right), y);
    }
    glEnd();
    return true;
}

void BackgroundBlur::Shutdown() {
    if (SDL_GL_GetCurrentContext()) {
        impl_->ReleaseTargets();
        impl_->ReleaseProgram();
    }
    *impl_ = Impl{};
}

} // namespace ui
} // namespace cse
