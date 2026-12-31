#include "shaders/shader_code.h"
#include "test_support.h"
#include <array>
#include <cstdint>
#include <set>
#include <string>
#include <vector>

// Compares the shaders of every format with the catalog. With the argument "device" it also creates each shader and
// each pairing the renderer uses on the driver named by CSE_GPU_TEST_DRIVER.
namespace {

using namespace cse::render;
using fixture::Fail;

// Names of the functions found in embedded code, marked with their stage.
using Functions = std::set<std::string>;

std::string Function(const std::string& name, SDL_GPUShaderStage stage) {
    return name + (stage == SDL_GPU_SHADERSTAGE_VERTEX ? " (vertex)" : " (fragment)");
}

template<typename Integer>
Integer Read(const GpuShaderCode& code, std::size_t offset) {
    if (offset > code.size || code.size - offset < sizeof(Integer)) {
        Fail("Embedded shader code ends early");
    }
    Integer value = 0;
    std::memcpy(&value, code.data + offset, sizeof(value));
    return value;
}

bool StartsWith(const GpuShaderCode& code, const char* magic) {
    const std::size_t length = std::strlen(magic);
    return code.size >= length && std::memcmp(code.data, magic, length) == 0;
}

// The entry points of a SPIR-V module.
Functions SpirvFunctions(const GpuShaderCode& code) {
    constexpr std::uint32_t kMagic = 0x07230203;
    constexpr std::size_t kHeaderBytes = 20;
    constexpr std::uint32_t kEntryPoint = 15;
    constexpr std::size_t kModelOffset = 4;
    constexpr std::size_t kNameOffset = 12;
    if (Read<std::uint32_t>(code, 0) != kMagic || code.size % sizeof(std::uint32_t) != 0) {
        Fail("Not a SPIR-V module");
    }
    Functions functions;
    for (std::size_t offset = kHeaderBytes; offset < code.size;) {
        const auto instruction = Read<std::uint32_t>(code, offset);
        const std::size_t length = (instruction >> 16) * sizeof(std::uint32_t);
        if (length == 0) {
            Fail("Malformed SPIR-V instruction");
        }
        if ((instruction & 0xffff) == kEntryPoint) {
            const auto model = Read<std::uint32_t>(code, offset + kModelOffset);
            functions.insert(Function(reinterpret_cast<const char*>(code.data + offset + kNameOffset),
                model == 0 ? SDL_GPU_SHADERSTAGE_VERTEX : SDL_GPU_SHADERSTAGE_FRAGMENT));
        }
        offset += length;
    }
    return functions;
}

// A DXBC container holds one program and does not record its name.
SDL_GPUShaderStage DxbcStage(const GpuShaderCode& code) {
    constexpr std::size_t kSizeOffset = 24;
    constexpr std::size_t kChunkCountOffset = 28;
    constexpr std::size_t kChunkTableOffset = 32;
    constexpr std::size_t kChunkHeaderBytes = 8;
    constexpr std::uint32_t kPixelProgram = 0;
    constexpr std::uint32_t kVertexProgram = 1;
    if (!StartsWith(code, "DXBC") || Read<std::uint32_t>(code, kSizeOffset) != code.size) {
        Fail("Not a complete DXBC container");
    }
    const auto chunks = Read<std::uint32_t>(code, kChunkCountOffset);
    for (std::uint32_t index = 0; index < chunks; ++index) {
        const std::size_t offset = Read<std::uint32_t>(code, kChunkTableOffset + index * sizeof(std::uint32_t));
        if (offset + kChunkHeaderBytes <= code.size && std::memcmp(code.data + offset, "SHEX", 4) == 0) {
            const auto program = Read<std::uint32_t>(code, offset + kChunkHeaderBytes) >> 16;
            if (program != kPixelProgram && program != kVertexProgram) {
                Fail("Unexpected DXBC program type");
            }
            return program == kVertexProgram ? SDL_GPU_SHADERSTAGE_VERTEX : SDL_GPU_SHADERSTAGE_FRAGMENT;
        }
    }
    Fail("DXBC container has no Shader Model 5 program");
}

// The functions of a Metal library: a counted list of records, each a run of tagged fields.
Functions MetalFunctions(const GpuShaderCode& code) {
    constexpr std::size_t kListOffset = 24;
    constexpr std::size_t kTagBytes = 4;
    constexpr std::size_t kFieldHeaderBytes = kTagBytes + sizeof(std::uint16_t);
    if (!StartsWith(code, "MTLB")) {
        Fail("Not a Metal library");
    }
    auto offset = static_cast<std::size_t>(Read<std::uint64_t>(code, kListOffset));
    const auto count = Read<std::uint32_t>(code, offset);
    offset += sizeof(count);
    Functions functions;
    for (std::uint32_t index = 0; index < count; ++index) {
        const auto recordBytes = Read<std::uint32_t>(code, offset);
        std::string name;
        std::uint8_t type = 0;
        std::size_t field = offset + sizeof(recordBytes);
        while (std::memcmp(code.data + field, "ENDT", kTagBytes) != 0) {
            const auto length = Read<std::uint16_t>(code, field + kTagBytes);
            const std::size_t value = field + kFieldHeaderBytes;
            if (std::memcmp(code.data + field, "NAME", kTagBytes) == 0) {
                name = reinterpret_cast<const char*>(code.data + value);
            } else if (std::memcmp(code.data + field, "TYPE", kTagBytes) == 0) {
                type = Read<std::uint8_t>(code, value);
            }
            field = value + length;
            Read<std::uint32_t>(code, field);
        }
        functions.insert(Function(name, type == 0 ? SDL_GPU_SHADERSTAGE_VERTEX : SDL_GPU_SHADERSTAGE_FRAGMENT));
        offset += recordBytes;
    }
    return functions;
}

bool IsBlit(GpuShaderId id) {
    return id == GpuShaderId::BlitVertex || id == GpuShaderId::BlitFragment;
}

void Expect(const char* format, const Functions& actual, const Functions& expected) {
    for (const auto& name : expected) {
        if (!actual.count(name)) {
            Fail(std::string(format) + " lacks " + name);
        }
    }
    for (const auto& name : actual) {
        if (!expected.count(name)) {
            Fail(std::string(format) + " has " + name + ", which is not in the catalog");
        }
    }
    std::printf("%s: %u shaders match the catalog\n", format, static_cast<unsigned>(actual.size()));
}

void TestEntrySets() {
    Functions expected;
    Functions expectedMetal;
    Functions spirv;
    Functions dxbc;
    Functions metal;
    std::set<const unsigned char*> modules;
    for (std::size_t index = 0; index < kGpuShaderCount; ++index) {
        const auto id = static_cast<GpuShaderId>(index);
        const auto& info = ShaderInfo(id);
        const auto function = Function(info.entrypoint, info.stage);
        if (!expected.insert(function).second) {
            Fail("The catalog lists " + function + " twice");
        }

        const auto spirvCode = ShaderCode(SDL_GPU_SHADERFORMAT_SPIRV, id);
        const auto dxbcCode = ShaderCode(SDL_GPU_SHADERFORMAT_DXBC, id);
        if (!spirvCode.data || !dxbcCode.data) {
            Fail("No SPIR-V or DXBC for " + function);
        }
        if (!modules.insert(spirvCode.data).second || !modules.insert(dxbcCode.data).second) {
            Fail(function + " shares its code with another entry");
        }
        const auto entries = SpirvFunctions(spirvCode);
        if (entries != Functions{function}) {
            Fail("The SPIR-V module for " + function + " holds other entry points");
        }
        spirv.insert(entries.begin(), entries.end());
        dxbc.insert(Function(info.entrypoint, DxbcStage(dxbcCode)));

        const auto metalCode = ShaderCode(SDL_GPU_SHADERFORMAT_METALLIB, id);
#ifdef __APPLE__
        if (IsBlit(id) != (metalCode.data == nullptr)) {
            Fail("Unexpected Metal code state for " + function);
        }
        if (metalCode.data) {
            expectedMetal.insert(function);
            const auto functions = MetalFunctions(metalCode);
            if (!functions.count(function)) {
                Fail("The Metal library for " + function + " does not hold it");
            }
            metal.insert(functions.begin(), functions.end());
        }
#else
        if (metalCode.data) {
            Fail("Metal code outside macOS");
        }
#endif
    }
    Expect("SPIR-V", spirv, expected);
    Expect("DXBC", dxbc, expected);
#ifdef __APPLE__
    Expect("Metal", metal, expectedMetal);
#endif
}

void TestMissingFormat() {
    if (ShaderCode(SDL_GPU_SHADERFORMAT_DXIL, GpuShaderId::LegacyVertex).data) {
        Fail("The build claims to have DXIL");
    }
    SDL_ClearError();
    if (CreateGpuShader(nullptr, SDL_GPU_SHADERFORMAT_DXIL, GpuShaderId::LegacyVertex) || !*SDL_GetError()) {
        Fail("A missing format must fail with an error");
    }
}

struct VertexLayout {
    GpuShaderId shader;
    std::vector<SDL_GPUVertexElementFormat> attributes;
};

Uint32 ElementBytes(SDL_GPUVertexElementFormat format) {
    switch (format) {
    case SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2:
        return 2 * sizeof(float);
    case SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3:
        return 3 * sizeof(float);
    default:
        return 4 * sizeof(float);
    }
}

class PipelineFixture {
public:
    PipelineFixture() {
        const auto& traits = fixture::TestTraits();
        GpuDeviceOptions options;
        options.debug = true;
        options.allowSoftware = true;
        std::string error;
        device_ = CreateGpuDevice(traits.backend, options, error);
        if (!device_) {
            Fail("Create device: " + error);
        }
        fixture::ReportDevice(device_);
        for (std::size_t index = 0; index < kGpuShaderCount; ++index) {
            const auto id = static_cast<GpuShaderId>(index);
            if (traits.shaderFormat == SDL_GPU_SHADERFORMAT_METALLIB && IsBlit(id)) {
                continue;
            }
            shaders_[index] = CreateGpuShader(device_, traits.shaderFormat, id);
            if (!shaders_[index]) {
                Fail(std::string("Create ") + ShaderInfo(id).entrypoint + ": " + SDL_GetError());
            }
            ++shaderCount_;
        }
    }

    ~PipelineFixture() {
        for (auto* shader : shaders_) {
            if (shader) {
                SDL_ReleaseGPUShader(device_, shader);
            }
        }
        SDL_DestroyGPUDevice(device_);
    }

    PipelineFixture(const PipelineFixture&) = delete;
    PipelineFixture& operator=(const PipelineFixture&) = delete;

    void Create(const VertexLayout& layout, GpuShaderId fragment,
        SDL_GPUTextureFormat color = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, bool depth = false,
        SDL_GPUSampleCount samples = SDL_GPU_SAMPLECOUNT_1,
        SDL_GPUTextureFormat second = SDL_GPU_TEXTUREFORMAT_INVALID) {
        std::vector<SDL_GPUVertexAttribute> attributes;
        SDL_GPUVertexBufferDescription buffer{};
        buffer.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
        for (const auto format : layout.attributes) {
            SDL_GPUVertexAttribute attribute{};
            attribute.location = static_cast<Uint32>(attributes.size());
            attribute.format = format;
            attribute.offset = buffer.pitch;
            buffer.pitch += ElementBytes(format);
            attributes.push_back(attribute);
        }
        std::array<SDL_GPUColorTargetDescription, 2> targets{};
        targets[0].format = color;
        targets[1].format = second;
        SDL_GPUGraphicsPipelineCreateInfo info{};
        info.vertex_shader = shaders_[static_cast<std::size_t>(layout.shader)];
        info.fragment_shader = shaders_[static_cast<std::size_t>(fragment)];
        if (!attributes.empty()) {
            info.vertex_input_state.vertex_buffer_descriptions = &buffer;
            info.vertex_input_state.num_vertex_buffers = 1;
            info.vertex_input_state.vertex_attributes = attributes.data();
            info.vertex_input_state.num_vertex_attributes = static_cast<Uint32>(attributes.size());
        }
        info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        info.rasterizer_state.enable_depth_clip = true;
        info.multisample_state.sample_count = samples;
        info.target_info.color_target_descriptions = targets.data();
        info.target_info.num_color_targets = second == SDL_GPU_TEXTUREFORMAT_INVALID ? 1 : 2;
        if (depth) {
            info.target_info.has_depth_stencil_target = true;
            info.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
            info.depth_stencil_state.enable_depth_test = true;
            info.depth_stencil_state.enable_depth_write = true;
            info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
        }
        auto* pipeline = SDL_CreateGPUGraphicsPipeline(device_, &info);
        if (!pipeline) {
            Fail(std::string("Pipeline ") + ShaderInfo(layout.shader).entrypoint + " + " +
                ShaderInfo(fragment).entrypoint + ": " + SDL_GetError());
        }
        SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
        ++pipelineCount_;
    }

    bool Supports(SDL_GPUSampleCount samples) const {
        return SDL_GPUTextureSupportsSampleCount(device_, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, samples) &&
            SDL_GPUTextureSupportsSampleCount(device_, SDL_GPU_TEXTUREFORMAT_D32_FLOAT, samples);
    }

    bool Has(GpuShaderId id) const {
        return shaders_[static_cast<std::size_t>(id)] != nullptr;
    }

    void Report() const {
        std::printf("created %u shaders and %u pipelines\n", shaderCount_, pipelineCount_);
    }

private:
    SDL_GPUDevice* device_ = nullptr;
    std::array<SDL_GPUShader*, kGpuShaderCount> shaders_{};
    unsigned shaderCount_ = 0;
    unsigned pipelineCount_ = 0;
};

void TestPipelines() {
    constexpr auto kFloat2 = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    constexpr auto kFloat3 = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
    constexpr auto kFloat4 = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
    fixture::FailOnSdlAssertions();
    PipelineFixture pipelines;

    const std::vector<VertexLayout> legacyLayouts{
        {GpuShaderId::LegacyVertex, {kFloat4, kFloat4, kFloat4, kFloat4, kFloat4}},
        {GpuShaderId::LegacyWorldVertex, {kFloat3, kFloat2, kFloat2}},
        {GpuShaderId::LegacySingleTextureVertex, {kFloat4, kFloat4, kFloat4}},
        {GpuShaderId::LegacyCompactSingleTextureVertex, {kFloat3, kFloat4, kFloat2}},
    };
    for (const auto& layout : legacyLayouts) {
        for (const auto fragment : {GpuShaderId::LegacyFragmentHardwareSampling,
            GpuShaderId::LegacyFragmentAlphaTestHardwareSampling, GpuShaderId::LegacyFragment,
            GpuShaderId::LegacyFragmentAlphaTest, GpuShaderId::LegacySingleTextureFragment,
            GpuShaderId::LegacySingleTextureFragmentAlphaTest, GpuShaderId::LegacyFragmentCoverage,
            GpuShaderId::LegacySingleTextureFragmentCoverage, GpuShaderId::LegacyWaterFragment}) {
            pipelines.Create(layout, fragment, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, true);
        }
        for (const auto fragment : {GpuShaderId::LegacyFragmentHardwareSamplingFog,
            GpuShaderId::LegacyFragmentAlphaTestHardwareSamplingFog, GpuShaderId::LegacyFragmentFog,
            GpuShaderId::LegacyFragmentAlphaTestFog, GpuShaderId::LegacyFragmentCoverageFog,
            GpuShaderId::LegacySingleTextureFragmentFog, GpuShaderId::LegacySingleTextureFragmentAlphaTestFog,
            GpuShaderId::LegacySingleTextureFragmentCoverageFog, GpuShaderId::LegacyWaterFragmentFog,
            GpuShaderId::LegacySkyFragmentFog, GpuShaderId::LegacyFragmentHardwareSamplingSmooth,
            GpuShaderId::LegacyFragmentAlphaTestHardwareSamplingSmooth, GpuShaderId::LegacyFragmentCoverageSmooth,
            GpuShaderId::LegacySingleTextureFragmentSmooth, GpuShaderId::LegacySingleTextureFragmentAlphaTestSmooth,
            GpuShaderId::LegacySingleTextureFragmentCoverageSmooth, GpuShaderId::LegacyWaterFragmentSmooth}) {
            for (const auto samples : {SDL_GPU_SAMPLECOUNT_1, SDL_GPU_SAMPLECOUNT_2, SDL_GPU_SAMPLECOUNT_4,
                SDL_GPU_SAMPLECOUNT_8}) {
                if (pipelines.Supports(samples)) {
                    pipelines.Create(layout, fragment, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, true, samples);
                }
            }
        }
    }

    const std::vector<SDL_GPUVertexElementFormat> effectAttributes{
        kFloat2, kFloat4, kFloat4, kFloat4, kFloat4, kFloat4};
    const VertexLayout effect{GpuShaderId::RadarVertex, effectAttributes};
    for (const auto fragment : {GpuShaderId::RadarPrimitive, GpuShaderId::RadarMask, GpuShaderId::RadarTone,
        GpuShaderId::RadarFilter, GpuShaderId::RadarBackdrop, GpuShaderId::NightVisionBright,
        GpuShaderId::NightVisionComposite}) {
        pipelines.Create(effect, fragment);
    }
    pipelines.Create(effect, GpuShaderId::RadarMesh, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, true);
    pipelines.Create(effect, GpuShaderId::NightVisionAdapt, SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT);
    pipelines.Create({GpuShaderId::GlassVertex, effectAttributes}, GpuShaderId::GlassFragment);
    const VertexLayout smoke{GpuShaderId::SmokeVertex, {}};
    for (const auto fragment : {GpuShaderId::SmokeDepthRangeSamples, GpuShaderId::SmokeDepthRangeUsualSamples,
        GpuShaderId::SmokeDepthRangeSingle, GpuShaderId::SmokeDepthRangeReduce}) {
        pipelines.Create(smoke, fragment, SDL_GPU_TEXTUREFORMAT_R32G32_FLOAT);
    }
    pipelines.Create(smoke, GpuShaderId::SmokeVolume, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
    pipelines.Create(smoke, GpuShaderId::SmokeVolumeFog, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, false,
        SDL_GPU_SAMPLECOUNT_1, SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT);
    pipelines.Create(smoke, GpuShaderId::SmokeCompositeSingle);
    pipelines.Create(smoke, GpuShaderId::SmokeCompositeSingleFog);
    for (const auto fragment : {GpuShaderId::SmokeCompositeSamples, GpuShaderId::SmokeCompositeUsualSamples,
        GpuShaderId::SmokeCompositeSamplesFog, GpuShaderId::SmokeCompositeUsualSamplesFog}) {
        pipelines.Create(smoke, fragment, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, false, SDL_GPU_SAMPLECOUNT_4);
    }
    pipelines.Create({GpuShaderId::FogSkyVertex, {kFloat3}}, GpuShaderId::FogSkyDepth,
        SDL_GPU_TEXTUREFORMAT_R16_FLOAT);
    for (const auto fragment : {GpuShaderId::FogLight, GpuShaderId::FogBlocks, GpuShaderId::FogSum}) {
        pipelines.Create({GpuShaderId::FogVertex, {}}, fragment, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
    }
    const VertexLayout occlusion{GpuShaderId::OcclusionVertex, {}};
    for (const auto fragment : {GpuShaderId::OcclusionDepthSamples, GpuShaderId::OcclusionDepthSingle}) {
        pipelines.Create(occlusion, fragment, SDL_GPU_TEXTUREFORMAT_R32_FLOAT);
    }
    for (const auto fragment : {GpuShaderId::OcclusionSearchHigh, GpuShaderId::OcclusionSearchLow,
        GpuShaderId::OcclusionFilter}) {
        pipelines.Create(occlusion, fragment, SDL_GPU_TEXTUREFORMAT_R8_UNORM);
    }
    pipelines.Create(occlusion, GpuShaderId::OcclusionCompositeSingle);
    pipelines.Create(occlusion, GpuShaderId::OcclusionCompositeSingleFog);
    for (const auto fragment : {GpuShaderId::OcclusionCompositeUsualSamples,
        GpuShaderId::OcclusionCompositeFirstSample, GpuShaderId::OcclusionCompositeUsualSamplesFog,
        GpuShaderId::OcclusionCompositeFirstSampleFog}) {
        pipelines.Create(occlusion, fragment, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, false, SDL_GPU_SAMPLECOUNT_4);
    }
    const VertexLayout bloom{GpuShaderId::BloomVertex, {}};
    for (const auto fragment : {GpuShaderId::BloomReduce, GpuShaderId::BloomMix}) {
        pipelines.Create(bloom, fragment, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
    }
    const VertexLayout bloomLamps{GpuShaderId::BloomLampVertex, {
        SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4,
        SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4}};
    for (const auto fragment : {GpuShaderId::BloomFindLampsSamples, GpuShaderId::BloomFindLampsSingle,
        GpuShaderId::BloomShowLampsSamples, GpuShaderId::BloomShowLampsSingle}) {
        pipelines.Create(bloomLamps, fragment);
    }
    pipelines.Create(bloom, GpuShaderId::BloomComposite);
    if (pipelines.Has(GpuShaderId::BlitVertex)) {
        pipelines.Create({GpuShaderId::BlitVertex, {}}, GpuShaderId::BlitFragment);
    }
    pipelines.Report();
}

}

int main(int argc, char** argv) {
    TestEntrySets();
    TestMissingFormat();
    if (argc > 1 && std::strcmp(argv[1], "device") == 0) {
        if (!SDL_Init(SDL_INIT_VIDEO)) {
            Fail(std::string("Initialize SDL: ") + SDL_GetError());
        }
        TestPipelines();
        SDL_Quit();
    }
    std::puts("PASS shader catalog");
    return EXIT_SUCCESS;
}
