#pragma once

#include "gpu_effect_view.h"
#include "gpu_session.h"

#include <SDL3/SDL_gpu.h>

#include <algorithm>
#include <array>
#include <iterator>

namespace cse {
namespace render {

// SmokeFogConstants of shared/soft_smoke.h, which explains the members. The fog variants of every effect read it as
// their second uniform block.
struct EffectFogConstants {
    float color[4];
    float viewport[4];
    float kind[4];
};
static_assert(sizeof(EffectFogConstants) == 48, "Effect fog uniform layout");

// scene is what the session has while the effect is drawn. Without its grid, matched and free fog count as flat fog.
inline EffectFogConstants MakeEffectFogConstants(const EffectFog& fog, const SceneFog& scene) {
    EffectFogConstants constants{};
    std::copy(std::begin(fog.color), std::end(fog.color), constants.color);
    constants.color[3] = fog.density;
    std::copy(scene.constants.viewport.begin(), scene.constants.viewport.end(), constants.viewport);
    constants.kind[0] = static_cast<float>(scene.grid ? fog.kind : EffectFogKind::Flat);
    return constants;
}

// What the fog variants of every effect read behind their own textures. In a view without a grid they read none of it,
// but each slot has to hold a volume all the same, for which unread will do.
inline std::array<SDL_GPUTextureSamplerBinding, 3> EffectFogTextures(const SceneFog& scene,
    const SDL_GPUTextureSamplerBinding& unread) {
    if (!scene.grid) {
        return {{unread, unread, unread}};
    }
    return {{{scene.grid, scene.sampler}, {scene.sunGrid, scene.sampler}, {scene.skyGrid, scene.sampler}}};
}

// The uniform blocks of the fog variants behind that of the effect itself.
inline void PushEffectFog(SDL_GPUCommandBuffer* command, const EffectFog& fog, const SceneFog& scene) {
    constexpr Uint32 kFogSlot = 1;
    constexpr Uint32 kFillSlot = 2;
    const EffectFogConstants constants = MakeEffectFogConstants(fog, scene);
    SDL_PushGPUFragmentUniformData(command, kFogSlot, &constants, sizeof(constants));
    SDL_PushGPUFragmentUniformData(command, kFillSlot, &scene.fill, sizeof(scene.fill));
}

} // namespace render
} // namespace cse
