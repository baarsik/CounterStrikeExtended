#include "night_vision_gl.h"
#include "gl_effect_state.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>
#include <SDL3/SDL_opengl_glext.h>
#include <array>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

namespace cse {
namespace render {
namespace {
namespace nv = nightvision;
using gl_effect::Quad;
using gl_effect::StateGuard;

// The halo and the brightness measurement start from a quarter-resolution copy of the scene.
constexpr int kDownsample = 4;
// The measurement chain halves the quarter copy until one texel remains.
constexpr int kMeasureReduction = 2;
// OpenGL 3.0 made floating-point color targets core; older contexts need GL_ARB_texture_float.
constexpr int kFloatTargetMajorVersion = 3;
constexpr GLsizei kInfoLogSize = 2048;
constexpr int kAdaptedCount = 2;
constexpr int kSceneUnit = 0;
constexpr int kSecondUnit = 1;
constexpr int kThirdUnit = 2;

constexpr char kVertexSource[] = R"(#version 120
void main() {
    gl_TexCoord[0] = gl_MultiTexCoord0;
    gl_Position = gl_Vertex;
}
)";

// Mirrors Luminance, ToneCurve and Gain in night_vision_policy.h.
constexpr char kCommonSource[] = R"(
uniform vec3 luminanceWeights;
uniform float targetBrightness;
uniform float minimumGain;
uniform float maximumGain;
uniform float minimumMeasure;
uniform float toneShoulder;

float Luminance(vec3 color) {
    return dot(color, luminanceWeights);
}

float ToneCurve(float exposed) {
    return 1.0 - exp(-toneShoulder * max(exposed, 0.0));
}

float Gain(float adapted, float exposureEv) {
    return clamp(targetBrightness * exp2(exposureEv) / max(adapted, minimumMeasure), minimumGain, maximumGain);
}
)";

// Mirrors Adapt and MeasuredWithFade; the adapted value is kept in the red channel of a 1x1 32-bit float target.
// Half floats stall at high frame rates, where one frame's step falls below half a half-float ULP.
constexpr char kAdaptSource[] = R"(
uniform sampler2D measureTexture;
uniform sampler2D previousTexture;
uniform float fadeLuminance;
uniform float fadeOpacity;
uniform float brightenWeight;
uniform float darkenWeight;
uniform bool holdFade;
uniform bool resetAdaptation;

void main() {
    vec2 uv = gl_TexCoord[0].xy;
    float scene = Luminance(texture2D(measureTexture, uv).rgb);
    float measured = max(scene, scene + (fadeLuminance - scene) * fadeOpacity);
    float previous = texture2D(previousTexture, uv).r;
    float weight = measured > previous ? brightenWeight : (holdFade && measured > scene ? 0.0 : darkenWeight);
    float adapted = resetAdaptation ? measured : previous + (measured - previous) * weight;
    gl_FragColor = vec4(adapted, adapted, adapted, 1.0);
}
)";

constexpr char kBrightSource[] = R"(
uniform sampler2D quarterTexture;
uniform sampler2D adaptedTexture;
uniform float exposureEv;
uniform float haloThreshold;

void main() {
    vec2 uv = gl_TexCoord[0].xy;
    float gain = Gain(texture2D(adaptedTexture, uv).r, exposureEv);
    float toned = ToneCurve(gain * Luminance(texture2D(quarterTexture, uv).rgb));
    float bright = max(toned - haloThreshold, 0.0) / (1.0 - haloThreshold);
    gl_FragColor = vec4(bright, bright, bright, 1.0);
}
)";

constexpr char kBlurSource[] = R"(
uniform sampler2D haloTexture;
uniform vec2 haloStep;
uniform float haloWeights[HALO_TAPS];

void main() {
    vec2 uv = gl_TexCoord[0].xy;
    float sum = 0.0;
    for (int tap = 0; tap < HALO_TAPS; ++tap) {
        float offset = float(tap - HALO_RADIUS);
        sum += texture2D(haloTexture, uv + haloStep * offset).r * haloWeights[tap];
    }
    gl_FragColor = vec4(sum, sum, sum, 1.0);
}
)";

// Mirrors LitLuminance, GrainAmplitude, Ramp and Vignette in night_vision_policy.h.
constexpr char kCompositeSource[] = R"(
uniform sampler2D sceneTexture;
uniform sampler2D haloTexture;
uniform sampler2D adaptedTexture;
uniform vec2 sceneTexel;
uniform vec2 rectangleOrigin;
uniform float exposureEv;
uniform float fadeGlow;
uniform float softness;
uniform float haloStrength;
uniform float grainStrength;
uniform float grainFloor;
uniform float grainGainShare;
uniform float grainHalf;
uniform float grainSeed;
uniform float grainScale;
uniform float grainHashScale;
uniform float grainHashOffset;
uniform float center;
uniform float vignetteStrength;
uniform float vignetteStart;
uniform float rampMidpoint;
uniform vec3 rampShadow;
uniform vec3 rampMid;
uniform vec3 rampHigh;

float SceneLuminance(vec2 uv) {
    return Luminance(texture2D(sceneTexture, uv).rgb);
}

float Hash(vec3 position) {
    position = fract(position * grainHashScale);
    position += dot(position, position.zyx + grainHashOffset);
    return fract((position.x + position.y) * position.z);
}

float GrainAmplitude(float toned, float gain) {
    return grainStrength * (grainFloor + (1.0 - grainFloor) * (1.0 - toned)) *
        (grainGainShare + grainHalf * gain / maximumGain);
}

vec3 Ramp(float toned) {
    float t = clamp(toned, 0.0, 1.0);
    if (t <= rampMidpoint) {
        return mix(rampShadow, rampMid, t / rampMidpoint);
    }
    return mix(rampMid, rampHigh, (t - rampMidpoint) / (1.0 - rampMidpoint));
}

float Vignette(vec2 uv) {
    float radius = length((uv - center) * 2.0) / sqrt(2.0);
    return 1.0 - vignetteStrength * smoothstep(vignetteStart, 1.0, radius);
}

void main() {
    vec2 uv = gl_TexCoord[0].xy;
    float diagonals = SceneLuminance(uv - sceneTexel) + SceneLuminance(uv + sceneTexel) +
        SceneLuminance(uv + vec2(sceneTexel.x, -sceneTexel.y)) + SceneLuminance(uv + vec2(-sceneTexel.x, sceneTexel.y));
    float luminance = mix(SceneLuminance(uv), diagonals / 4.0, softness) + fadeGlow;
    float gain = Gain(texture2D(adaptedTexture, uv).r, exposureEv);
    float toned = ToneCurve(gain * luminance) + texture2D(haloTexture, uv).r * haloStrength;
    vec2 pixel = floor(gl_FragCoord.xy - rectangleOrigin);
    float noise = (Hash(vec3(pixel, grainSeed)) - center) * 2.0;
    toned = clamp(toned + noise * GrainAmplitude(toned, gain) * grainScale, 0.0, 1.0);
    gl_FragColor = vec4(Ramp(toned) * Vignette(uv), 1.0);
}
)";

enum ProgramId {
    AdaptProgram,
    BrightProgram,
    BlurProgram,
    CompositeProgram,
    ProgramCount
};

struct ProgramSource {
    const char* name;
    const char* body;
};

constexpr std::array<ProgramSource, ProgramCount> kPrograms{{
    {"adapt", kAdaptSource},
    {"bright", kBrightSource},
    {"blur", kBlurSource},
    {"composite", kCompositeSource},
}};

// Uniforms that change per frame; their locations are cached per program (-1 where a program lacks one).
enum FrameUniform {
    FadeLuminance,
    FadeOpacity,
    FadeGlow,
    BrightenWeight,
    DarkenWeight,
    HoldFade,
    ResetAdaptation,
    ExposureEv,
    HaloStep,
    SceneTexel,
    RectangleOrigin,
    GrainSeed,
    GrainScale,
    RampShadow,
    RampMid,
    RampHigh,
    FrameUniformCount
};

constexpr std::array<const char*, FrameUniformCount> kFrameUniformNames{
    "fadeLuminance", "fadeOpacity", "fadeGlow", "brightenWeight", "darkenWeight", "holdFade", "resetAdaptation",
    "exposureEv", "haloStep", "sceneTexel", "rectangleOrigin", "grainSeed", "grainScale", "rampShadow", "rampMid",
    "rampHigh"};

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
    PFNGLUNIFORM1FPROC uniform1f = nullptr;
    PFNGLUNIFORM2FPROC uniform2f = nullptr;
    PFNGLUNIFORM3FPROC uniform3f = nullptr;
    PFNGLUNIFORM1FVPROC uniform1fv = nullptr;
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
    Load(functions.uniform1f, "glUniform1f");
    Load(functions.uniform2f, "glUniform2f");
    Load(functions.uniform3f, "glUniform3f");
    Load(functions.uniform1fv, "glUniform1fv");
    return functions.createShader && functions.shaderSource && functions.compileShader && functions.getShader &&
        functions.shaderInfoLog && functions.deleteShader && functions.createProgram && functions.attachShader &&
        functions.linkProgram && functions.getProgram && functions.programInfoLog && functions.deleteProgram &&
        functions.uniformLocation && functions.uniform1i && functions.uniform1f && functions.uniform2f &&
        functions.uniform3f && functions.uniform1fv;
}

int Reduced(int size, int factor) {
    return (size + factor - 1) / factor;
}

// Normalized Gaussian weights exp(-o^2 / (2 sigma^2)) for offsets -kHaloRadius..kHaloRadius.
std::array<float, nv::kHaloTaps> HaloWeights() {
    std::array<float, nv::kHaloTaps> weights{};
    float sum = 0.0f;
    for (int tap = 0; tap < nv::kHaloTaps; ++tap) {
        const float offset = static_cast<float>(tap - nv::kHaloRadius);
        weights[tap] = std::exp(-offset * offset / (2.0f * nv::kHaloSigmaTexels * nv::kHaloSigmaTexels));
        sum += weights[tap];
    }
    for (float& weight : weights) {
        weight /= sum;
    }
    return weights;
}

struct RampColors {
    nv::Rgb shadow;
    nv::Rgb mid;
    nv::Rgb high;
};

RampColors RampFor(nv::Style style) {
    if (style == nv::Style::WhitePhosphor) {
        return {nv::kWhiteShadow, nv::kWhiteMid, nv::kWhiteHigh};
    }
    return {nv::kGreenShadow, nv::kGreenMid, nv::kGreenHigh};
}

struct Target {
    GLuint texture = 0;
    GLuint framebuffer = 0;
    int width = 0;
    int height = 0;
};
} // namespace

struct NightVisionGl::Impl {
    gl_effect::Functions gl;
    ShaderFunctions shaders;
    std::array<GLuint, ProgramCount> programs{};
    std::array<std::array<GLint, FrameUniformCount>, ProgramCount> locations{};
    std::array<Target, kAdaptedCount> adapted;
    int currentAdapted = 0;
    // True until an adaptation pass has written a value the next frame can continue from.
    bool adaptedEmpty = true;
    Target scene;
    Target quarter;
    Target haloA;
    Target haloB;
    std::vector<Target> measureChain;
    int width = 0;
    int height = 0;
    bool attempted = false;
    bool supported = false;
    std::string error;

    void ReleaseTarget(Target& target) {
        if (target.framebuffer && gl.deleteFramebuffers) {
            gl.deleteFramebuffers(1, &target.framebuffer);
        }
        if (target.texture) {
            glDeleteTextures(1, &target.texture);
        }
        target = Target{};
    }

    void ReleaseSizedTargets() {
        ReleaseTarget(scene);
        ReleaseTarget(quarter);
        ReleaseTarget(haloA);
        ReleaseTarget(haloB);
        for (Target& target : measureChain) {
            ReleaseTarget(target);
        }
        measureChain.clear();
        width = 0;
        height = 0;
    }

    void Release() {
        ReleaseSizedTargets();
        for (Target& target : adapted) {
            ReleaseTarget(target);
        }
        for (GLuint& program : programs) {
            if (program && shaders.deleteProgram) {
                shaders.deleteProgram(program);
            }
            program = 0;
        }
        adaptedEmpty = true;
    }

    bool CreateTarget(Target& target, int targetWidth, int targetHeight, GLint format, GLenum type, GLint filter) {
        glGenTextures(1, &target.texture);
        glBindTexture(GL_TEXTURE_2D, target.texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, format, targetWidth, targetHeight, 0, GL_RGBA, type, nullptr);
        gl.genFramebuffers(1, &target.framebuffer);
        gl.bindFramebuffer(GL_FRAMEBUFFER, target.framebuffer);
        gl.framebufferTexture(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target.texture, 0);
        const GLenum status = gl.checkFramebuffer(GL_FRAMEBUFFER);
        if (!target.texture || !target.framebuffer || status != GL_FRAMEBUFFER_COMPLETE) {
            error = "night vision framebuffer " + std::to_string(targetWidth) + "x" + std::to_string(targetHeight) +
                (format == GL_RGBA32F ? " GL_RGBA32F" : " GL_RGBA8") + " is incomplete (status " +
                std::to_string(status) + ")";
            return false;
        }
        target.width = targetWidth;
        target.height = targetHeight;
        return true;
    }

    bool CreateColorTarget(Target& target, int targetWidth, int targetHeight, GLint filter) {
        return CreateTarget(target, targetWidth, targetHeight, GL_RGBA8, GL_UNSIGNED_BYTE, filter);
    }

    GLuint CompileShader(GLenum kind, const std::string& source, const char* name) {
        const GLuint shader = shaders.createShader(kind);
        const char* text = source.c_str();
        shaders.shaderSource(shader, 1, &text, nullptr);
        shaders.compileShader(shader);
        GLint compiled = GL_FALSE;
        shaders.getShader(shader, GL_COMPILE_STATUS, &compiled);
        if (compiled != GL_TRUE) {
            std::array<GLchar, kInfoLogSize> log{};
            shaders.shaderInfoLog(shader, kInfoLogSize, nullptr, log.data());
            error = std::string("night vision ") + name + " shader failed to compile: " + log.data();
            shaders.deleteShader(shader);
            return 0;
        }
        return shader;
    }

    bool BuildProgram(ProgramId id) {
        const std::string header = "#version 120\n#define HALO_RADIUS " + std::to_string(nv::kHaloRadius) +
            "\n#define HALO_TAPS " + std::to_string(nv::kHaloTaps) + "\n";
        const ProgramSource& source = kPrograms[id];
        const GLuint vertex = CompileShader(GL_VERTEX_SHADER, kVertexSource, source.name);
        if (!vertex) {
            return false;
        }
        const GLuint fragment = CompileShader(GL_FRAGMENT_SHADER, header + kCommonSource + source.body, source.name);
        if (!fragment) {
            shaders.deleteShader(vertex);
            return false;
        }
        const GLuint program = shaders.createProgram();
        shaders.attachShader(program, vertex);
        shaders.attachShader(program, fragment);
        shaders.linkProgram(program);
        // The program keeps the attached shaders alive; deleting them here frees them with the program.
        shaders.deleteShader(vertex);
        shaders.deleteShader(fragment);
        GLint linked = GL_FALSE;
        shaders.getProgram(program, GL_LINK_STATUS, &linked);
        if (linked != GL_TRUE) {
            std::array<GLchar, kInfoLogSize> log{};
            shaders.programInfoLog(program, kInfoLogSize, nullptr, log.data());
            error = std::string("night vision ") + source.name + " program failed to link: " + log.data();
            shaders.deleteProgram(program);
            return false;
        }
        programs[id] = program;
        for (int uniform = 0; uniform < FrameUniformCount; ++uniform) {
            locations[id][uniform] = shaders.uniformLocation(program, kFrameUniformNames[uniform]);
        }
        SetConstants(id);
        return true;
    }

    // Policy constants never change, so each program receives them once after linking.
    void SetConstants(ProgramId id) {
        const GLuint program = programs[id];
        gl.useProgram(program);
        const auto set = [&](const char* name, float value) {
            shaders.uniform1f(shaders.uniformLocation(program, name), value);
        };
        const auto sampler = [&](const char* name, int unit) {
            shaders.uniform1i(shaders.uniformLocation(program, name), unit);
        };
        shaders.uniform3f(shaders.uniformLocation(program, "luminanceWeights"), nv::kRedWeight, nv::kGreenWeight,
            nv::kBlueWeight);
        set("targetBrightness", nv::kTargetBrightness);
        set("minimumGain", nv::kMinimumGain);
        set("maximumGain", nv::kMaximumGain);
        set("minimumMeasure", nv::kMinimumMeasure);
        set("toneShoulder", nv::kToneShoulder);
        set("haloThreshold", nv::kHaloThreshold);
        set("haloStrength", nv::kHaloStrength);
        set("softness", nv::kSoftness);
        set("grainStrength", nv::kGrainStrength);
        set("grainFloor", nv::kGrainFloor);
        set("grainGainShare", nv::kGrainGainShare);
        set("grainHalf", nv::kHalf);
        set("grainHashScale", nv::kGrainHashScale);
        set("grainHashOffset", nv::kGrainHashOffset);
        set("center", nv::kCenter);
        set("vignetteStrength", nv::kVignetteStrength);
        set("vignetteStart", nv::kVignetteStart);
        set("rampMidpoint", nv::kRampMidpoint);
        const std::array<float, nv::kHaloTaps> weights = HaloWeights();
        shaders.uniform1fv(shaders.uniformLocation(program, "haloWeights"), nv::kHaloTaps, weights.data());
        sampler("measureTexture", kSceneUnit);
        sampler("previousTexture", kSecondUnit);
        sampler("quarterTexture", kSceneUnit);
        sampler("sceneTexture", kSceneUnit);
        // The halo is the only input of the blur but the second input of the composite.
        const bool composite = id == CompositeProgram;
        sampler("haloTexture", composite ? kSecondUnit : kSceneUnit);
        sampler("adaptedTexture", composite ? kThirdUnit : kSecondUnit);
    }

    bool Initialize() {
        if (!gl_effect::LoadFunctions(gl)) {
            error = "night vision needs framebuffer objects with framebuffer blit";
            return false;
        }
        const char* version = reinterpret_cast<const char*>(glGetString(GL_VERSION));
        const bool floatTargets = (version && std::atoi(version) >= kFloatTargetMajorVersion) ||
            SDL_GL_ExtensionSupported("GL_ARB_texture_float");
        if (!floatTargets) {
            error = "night vision needs GL_RGBA32F render targets (OpenGL 3.0 or GL_ARB_texture_float)";
            return false;
        }
        if (!LoadShaderFunctions(shaders)) {
            error = "night vision needs OpenGL 2.0 shader entry points";
            return false;
        }
        StateGuard saved(gl);
        for (int id = 0; id < ProgramCount; ++id) {
            if (!BuildProgram(static_cast<ProgramId>(id))) {
                return false;
            }
        }
        for (Target& target : adapted) {
            if (!CreateTarget(target, 1, 1, GL_RGBA32F, GL_FLOAT, GL_NEAREST)) {
                return false;
            }
            glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
            glClear(GL_COLOR_BUFFER_BIT);
        }
        adaptedEmpty = true;
        return true;
    }

    bool AllocateTargets(int newWidth, int newHeight) {
        if (newWidth == width && newHeight == height) {
            return true;
        }
        ReleaseSizedTargets();
        GLint maximumSize = 0;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maximumSize);
        if (newWidth > maximumSize || newHeight > maximumSize) {
            error = "night vision rectangle " + std::to_string(newWidth) + "x" + std::to_string(newHeight) +
                " exceeds GL_MAX_TEXTURE_SIZE " + std::to_string(maximumSize);
            return false;
        }
        const int quarterWidth = Reduced(newWidth, kDownsample);
        const int quarterHeight = Reduced(newHeight, kDownsample);
        bool created = CreateColorTarget(scene, newWidth, newHeight, GL_NEAREST) &&
            CreateColorTarget(quarter, quarterWidth, quarterHeight, GL_LINEAR) &&
            CreateColorTarget(haloA, quarterWidth, quarterHeight, GL_LINEAR) &&
            CreateColorTarget(haloB, quarterWidth, quarterHeight, GL_LINEAR);
        int measureWidth = quarterWidth;
        int measureHeight = quarterHeight;
        while (created && (measureWidth > 1 || measureHeight > 1)) {
            measureWidth = Reduced(measureWidth, kMeasureReduction);
            measureHeight = Reduced(measureHeight, kMeasureReduction);
            measureChain.emplace_back();
            created = CreateColorTarget(measureChain.back(), measureWidth, measureHeight, GL_LINEAR);
        }
        if (!created) {
            ReleaseSizedTargets();
            return false;
        }
        width = newWidth;
        height = newHeight;
        // The previous adaptation belongs to another size; start again from this frame's measurement.
        adaptedEmpty = true;
        return true;
    }

    const Target& Measure() const {
        return measureChain.empty() ? quarter : measureChain.back();
    }

    void Bind(int unit, GLuint texture) {
        gl.activeTexture(GL_TEXTURE0 + unit);
        glBindTexture(GL_TEXTURE_2D, texture);
    }

    void LinearBlit(const Target& source, const Target& destination) {
        gl.bindFramebuffer(GL_READ_FRAMEBUFFER, source.framebuffer);
        glReadBuffer(GL_COLOR_ATTACHMENT0);
        gl.bindFramebuffer(GL_DRAW_FRAMEBUFFER, destination.framebuffer);
        glDrawBuffer(GL_COLOR_ATTACHMENT0);
        gl.blitFramebuffer(0, 0, source.width, source.height, 0, 0, destination.width, destination.height,
            GL_COLOR_BUFFER_BIT, GL_LINEAR);
    }

    void Draw(ProgramId id, const Target& destination) {
        gl.useProgram(programs[id]);
        gl.bindFramebuffer(GL_DRAW_FRAMEBUFFER, destination.framebuffer);
        glDrawBuffer(GL_COLOR_ATTACHMENT0);
        glViewport(0, 0, destination.width, destination.height);
        Quad(-1, -1, 1, 1, 0, 0, 1, 1);
    }

    GLint Location(ProgramId id, FrameUniform uniform) const {
        return locations[id][uniform];
    }

    // Resolves (multisampled sources cannot scale while resolving) and reduces the scene.
    void Capture(GLint sourceFramebuffer, GLint sourceBuffer, int x, int y) {
        gl.bindFramebuffer(GL_READ_FRAMEBUFFER, sourceFramebuffer);
        GLint sourceReadBuffer = 0;
        glGetIntegerv(GL_READ_BUFFER, &sourceReadBuffer);
        glReadBuffer(sourceBuffer);
        gl.bindFramebuffer(GL_DRAW_FRAMEBUFFER, scene.framebuffer);
        glDrawBuffer(GL_COLOR_ATTACHMENT0);
        gl.blitFramebuffer(x, y, x + width, y + height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glReadBuffer(sourceReadBuffer);
        LinearBlit(scene, quarter);
        const Target* previous = &quarter;
        for (const Target& level : measureChain) {
            LinearBlit(*previous, level);
            previous = &level;
        }
    }

    void Adapt(const nv::Frame& frame) {
        const int next = 1 - currentAdapted;
        Bind(kSceneUnit, Measure().texture);
        Bind(kSecondUnit, adapted[currentAdapted].texture);
        gl.useProgram(programs[AdaptProgram]);
        shaders.uniform1f(Location(AdaptProgram, FadeLuminance), frame.fadeLuminance);
        shaders.uniform1f(Location(AdaptProgram, FadeOpacity), frame.fadeOpacity);
        shaders.uniform1f(Location(AdaptProgram, BrightenWeight), frame.brightenWeight);
        shaders.uniform1f(Location(AdaptProgram, DarkenWeight), frame.darkenWeight);
        shaders.uniform1i(Location(AdaptProgram, HoldFade), frame.holdFade);
        shaders.uniform1i(Location(AdaptProgram, ResetAdaptation), frame.resetAdaptation || adaptedEmpty);
        Draw(AdaptProgram, adapted[next]);
        currentAdapted = next;
        adaptedEmpty = false;
    }

    void Halo(const nv::Frame& frame) {
        Bind(kSceneUnit, quarter.texture);
        Bind(kSecondUnit, adapted[currentAdapted].texture);
        gl.useProgram(programs[BrightProgram]);
        shaders.uniform1f(Location(BrightProgram, ExposureEv), frame.exposureEv);
        Draw(BrightProgram, haloA);
        gl.useProgram(programs[BlurProgram]);
        Bind(kSceneUnit, haloA.texture);
        shaders.uniform2f(Location(BlurProgram, HaloStep), 1.0f / haloA.width, 0.0f);
        Draw(BlurProgram, haloB);
        Bind(kSceneUnit, haloB.texture);
        shaders.uniform2f(Location(BlurProgram, HaloStep), 0.0f, 1.0f / haloB.height);
        Draw(BlurProgram, haloA);
    }

    void Composite(const nv::Frame& frame, GLint sourceFramebuffer, GLint sourceBuffer, int x, int y) {
        Bind(kSceneUnit, scene.texture);
        Bind(kSecondUnit, haloA.texture);
        Bind(kThirdUnit, adapted[currentAdapted].texture);
        gl.useProgram(programs[CompositeProgram]);
        const RampColors ramp = RampFor(frame.style);
        shaders.uniform1f(Location(CompositeProgram, ExposureEv), frame.exposureEv);
        shaders.uniform1f(Location(CompositeProgram, FadeGlow),
            nv::FadeGlow({frame.fadeLuminance, frame.fadeOpacity}));
        shaders.uniform2f(Location(CompositeProgram, SceneTexel), 1.0f / width, 1.0f / height);
        shaders.uniform2f(Location(CompositeProgram, RectangleOrigin), static_cast<float>(x), static_cast<float>(y));
        shaders.uniform1f(Location(CompositeProgram, GrainSeed), frame.grainSeed);
        shaders.uniform1f(Location(CompositeProgram, GrainScale), frame.grainScale);
        shaders.uniform3f(Location(CompositeProgram, RampShadow), ramp.shadow.r, ramp.shadow.g, ramp.shadow.b);
        shaders.uniform3f(Location(CompositeProgram, RampMid), ramp.mid.r, ramp.mid.g, ramp.mid.b);
        shaders.uniform3f(Location(CompositeProgram, RampHigh), ramp.high.r, ramp.high.g, ramp.high.b);
        gl.bindFramebuffer(GL_DRAW_FRAMEBUFFER, sourceFramebuffer);
        glDrawBuffer(sourceBuffer);
        glViewport(x, y, width, height);
        Quad(-1, -1, 1, 1, 0, 0, 1, 1);
    }
};

NightVisionGl::NightVisionGl() : impl_(std::make_unique<Impl>()) {}
NightVisionGl::~NightVisionGl() = default;

bool NightVisionGl::Supported() {
    Impl& state = *impl_;
    if (!SDL_GL_GetCurrentContext()) {
        state.error = "night vision needs a current OpenGL context";
        return false;
    }
    if (!state.attempted) {
        state.attempted = true;
        state.supported = state.Initialize();
        if (!state.supported) {
            state.Release();
        }
    }
    return state.supported;
}

bool NightVisionGl::Apply(const nightvision::Frame& frame, int x, int y, int width, int height) {
    Impl& state = *impl_;
    if (x < 0 || y < 0 || width <= 0 || height <= 0) {
        state.error = "night vision rectangle is empty or negative";
        return false;
    }
    if (!Supported()) {
        return false;
    }
    GLint sourceFramebuffer = 0;
    GLint sourceBuffer = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &sourceFramebuffer);
    glGetIntegerv(GL_DRAW_BUFFER, &sourceBuffer);
    StateGuard saved(state.gl);
    if (!state.AllocateTargets(width, height)) {
        return false;
    }
    glDisable(GL_BLEND);
    glDisable(GL_DITHER);
    state.Capture(sourceFramebuffer, sourceBuffer, x, y);
    state.Adapt(frame);
    state.Halo(frame);
    state.Composite(frame, sourceFramebuffer, sourceBuffer, x, y);
    return true;
}

const std::string& NightVisionGl::LastError() const {
    return impl_->error;
}

void NightVisionGl::Shutdown() {
    if (SDL_GL_GetCurrentContext()) {
        impl_->Release();
    }
    *impl_ = Impl{};
}

} // namespace render
} // namespace cse
