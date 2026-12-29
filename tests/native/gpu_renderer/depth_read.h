#pragma once

// Reads the scene's depth with the shaders of shaders/hlsl/depth_read.hlsl and shaders/metal/depth_read.metal.
#include "gpu_effect_pass.h"
#include "session_fixture.h"
#include "shaders/shader_code.h"
#include <array>
#include <vector>
#ifdef CSE_GPU_METAL
#include "metal_depth_read.h"
#endif
#ifdef CSE_GPU_D3D12
#include "shaders/generated/dxbc_depth_read.h"
#endif
#include "shaders/generated/spirv_depth_read.h"

namespace cse {
namespace render {
namespace fixture {

constexpr std::size_t kSamplesPerTexel = 4;

enum class DepthShader { Vertex, ReadSamples, ReadSingle, BlendSamples, BlendSingle };

struct DepthEntry {
    const char* name;
    GpuShaderCode dxbc;
    GpuShaderCode spirv;
};

#ifdef CSE_GPU_D3D12
#define CSE_TEST_DXBC(name) {kDxbc##name, sizeof(kDxbc##name)}
#else
#define CSE_TEST_DXBC(name) {}
#endif
#define CSE_TEST_ENTRY(name) {#name, CSE_TEST_DXBC(name), {kSpirv##name, sizeof(kSpirv##name)}}

// Indexed by DepthShader.
inline const std::array<DepthEntry, 5> kDepthEntries{{CSE_TEST_ENTRY(DepthReadVertex),
    CSE_TEST_ENTRY(ReadDepthSamplesFragment), CSE_TEST_ENTRY(ReadDepthSingleFragment),
    CSE_TEST_ENTRY(BlendDepthSamplesFragment), CSE_TEST_ENTRY(BlendDepthSingleFragment)}};

#undef CSE_TEST_ENTRY
#undef CSE_TEST_DXBC

inline SDL_GPUShader* CreateDepthShader(SDL_GPUDevice* device, DepthShader id) {
    const auto& entry = kDepthEntries[static_cast<std::size_t>(id)];
    GpuShaderCode code;
    switch (TestTraits().shaderFormat) {
#ifdef CSE_GPU_METAL
    case SDL_GPU_SHADERFORMAT_METALLIB:
        code = {kMetalDepthRead, sizeof(kMetalDepthRead)};
        break;
#endif
    case SDL_GPU_SHADERFORMAT_DXBC:
        code = entry.dxbc;
        break;
    default:
        code = entry.spirv;
        break;
    }
    const bool vertex = id == DepthShader::Vertex;
    SDL_GPUShaderCreateInfo info{};
    info.code = code.data;
    info.code_size = code.size;
    info.entrypoint = entry.name;
    info.format = TestTraits().shaderFormat;
    info.stage = vertex ? SDL_GPU_SHADERSTAGE_VERTEX : SDL_GPU_SHADERSTAGE_FRAGMENT;
    info.num_samplers = vertex ? 0u : 1u;
    auto* shader = SDL_CreateGPUShader(device, &info);
    if (!shader) {
        Fail(std::string(entry.name) + ": " + SDL_GetError());
    }
    return shader;
}

// Draws one triangle over the whole target, without a depth target.
inline SDL_GPUGraphicsPipeline* CreateDepthPipeline(SDL_GPUDevice* device, DepthShader fragment,
    SDL_GPUTextureFormat format, SDL_GPUSampleCount samples, bool blend) {
    SDL_GPUColorTargetDescription target{};
    target.format = format;
    target.blend_state.enable_blend = blend;
    target.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
    target.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    target.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
    target.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
    target.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    target.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.vertex_shader = CreateDepthShader(device, DepthShader::Vertex);
    info.fragment_shader = CreateDepthShader(device, fragment);
    info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    info.multisample_state.sample_count = samples;
    info.target_info.color_target_descriptions = &target;
    info.target_info.num_color_targets = 1;
    auto* pipeline = SDL_CreateGPUGraphicsPipeline(device, &info);
    if (!pipeline) {
        Fail(std::string("Depth pipeline: ") + SDL_GetError());
    }
    SDL_ReleaseGPUShader(device, info.vertex_shader);
    SDL_ReleaseGPUShader(device, info.fragment_shader);
    return pipeline;
}

inline SDL_GPUSampler* CreateNearestSampler(SDL_GPUDevice* device) {
    const SDL_GPUSamplerCreateInfo info{};
    auto* sampler = SDL_CreateGPUSampler(device, &info);
    if (!sampler) {
        Fail(std::string("Depth sampler: ") + SDL_GetError());
    }
    return sampler;
}

// Every sample of the scene's depth, row by row from the top with kSamplesPerTexel values for each pixel. A scene
// without multisampling repeats its one value.
inline std::vector<float> ReadDepthSamples(GpuSession& session, std::string& error) {
    constexpr SDL_GPUTextureFormat kSampleFormat = SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT;
    // Creating a texture lets SDL's Vulkan backend move others in memory. It copies them at once, without what the
    // commands that are still being recorded draw into them, so nothing may be pending here.
    CHECK(session.Finish(error));
    const auto access = session.EffectAccess();
    CHECK(access.depth);
    const std::size_t count = static_cast<std::size_t>(access.width) * access.height * kSamplesPerTexel;
    auto* device = access.device;
    SDL_GPUTextureCreateInfo textureInfo{};
    textureInfo.type = SDL_GPU_TEXTURETYPE_2D;
    textureInfo.format = kSampleFormat;
    textureInfo.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    textureInfo.width = access.width;
    textureInfo.height = access.height;
    textureInfo.layer_count_or_depth = 1;
    textureInfo.num_levels = 1;
    auto* output = SDL_CreateGPUTexture(device, &textureInfo);
    CHECK(output);
    SDL_GPUTransferBufferCreateInfo transferInfo{};
    transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    transferInfo.size = static_cast<Uint32>(count * sizeof(float));
    auto* transfer = SDL_CreateGPUTransferBuffer(device, &transferInfo);
    CHECK(transfer);
    auto* sampler = CreateNearestSampler(device);
    auto* pipeline = CreateDepthPipeline(device,
        access.samples == SDL_GPU_SAMPLECOUNT_1 ? DepthShader::ReadSingle : DepthShader::ReadSamples, kSampleFormat,
        SDL_GPU_SAMPLECOUNT_1, false);
    auto* command = session.Commands(error);
    CHECK(command);
    SDL_GPUColorTargetInfo color{};
    color.texture = output;
    color.load_op = SDL_GPU_LOADOP_CLEAR;
    color.store_op = SDL_GPU_STOREOP_STORE;
    GpuEffectPass pass;
    CHECK(pass.Begin(command, &color, 1, nullptr, error));
    SDL_BindGPUGraphicsPipeline(pass.Handle(), pipeline);
    const SDL_GPUTextureSamplerBinding depth{access.depth, sampler};
    CHECK(pass.BindFragmentTextures(0, &depth, 1, error));
    SDL_DrawGPUPrimitives(pass.Handle(), 3, 1, 0, 0);
    pass.End();
    auto* copy = SDL_BeginGPUCopyPass(command);
    CHECK(copy);
    SDL_GPUTextureRegion source{};
    source.texture = output;
    source.w = access.width;
    source.h = access.height;
    source.d = 1;
    SDL_GPUTextureTransferInfo destination{};
    destination.transfer_buffer = transfer;
    SDL_DownloadFromGPUTexture(copy, &source, &destination);
    SDL_EndGPUCopyPass(copy);
    CHECK(session.Finish(error));
    std::vector<float> values(count);
    const void* mapped = SDL_MapGPUTransferBuffer(device, transfer, false);
    CHECK(mapped);
    std::memcpy(values.data(), mapped, values.size() * sizeof(float));
    SDL_UnmapGPUTransferBuffer(device, transfer);
    SDL_ReleaseGPUGraphicsPipeline(device, pipeline);
    SDL_ReleaseGPUSampler(device, sampler);
    SDL_ReleaseGPUTransferBuffer(device, transfer);
    SDL_ReleaseGPUTexture(device, output);
    return values;
}

}
}
}
