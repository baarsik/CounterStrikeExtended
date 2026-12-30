#pragma once

#include "gpu_effect_view.h"
#include "gpu_session.h"

#include <algorithm>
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

} // namespace render
} // namespace cse
