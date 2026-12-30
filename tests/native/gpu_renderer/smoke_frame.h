#pragma once

// Smoke of the tests as the engine hands it to the renderer of soft smoke.

#include "soft_smoke_renderer.h"
#include "soft_smoke_shape.h"
#include "sprite.h"
#include "todays_smoke.h"

#include <algorithm>
#include <iterator>
#include <memory>
#include <vector>

namespace smoke_test {

inline std::shared_ptr<const cse::softsmoke::SmokeSprite> MakeRendererSprite(const Sprite& source) {
    auto sprite = std::make_shared<cse::softsmoke::SmokeSprite>();
    sprite->width = Sprite::Size;
    sprite->height = Sprite::Size;
    sprite->frames = Sprite::Frames;
    const auto* pixels = &source.pixels[0][0][0];
    sprite->pixels.assign(pixels, pixels + sizeof(source.pixels));
    return sprite;
}

// The rest of the frame must be complete.
inline void SetPuffs(const std::vector<Puff>& puffs, cse::softsmoke::SoftSmokeFrame& frame) {
    namespace softsmoke = cse::softsmoke;
    softsmoke::SpriteDensity density;
    density.Build(frame.sprite->pixels.data(), Sprite::Size * Sprite::Size, Sprite::Frames);
    for (const Puff& source : puffs) {
        softsmoke::Puff puff{};
        puff.origin[0] = static_cast<float>(source.centre.x);
        puff.origin[1] = static_cast<float>(source.centre.y);
        puff.origin[2] = static_cast<float>(source.centre.z);
        puff.side = static_cast<float>(source.side);
        puff.rollDegrees = static_cast<float>(source.rollDegrees);
        puff.frame = static_cast<std::uint32_t>(source.frame);
        puff.alpha = static_cast<std::uint8_t>(source.alpha);
        puff.grey = static_cast<std::uint8_t>(source.grey);
        softsmoke::PuffConstants constants;
        if (softsmoke::MakePuffConstants(puff, frame.eye, density, constants)) {
            frame.puffs.push_back(constants);
        }
    }
    if (frame.fog.kind != cse::render::EffectFogKind::None) {
        softsmoke::SortFromFar(frame.puffs);
    }
    softsmoke::View view{};
    std::copy(std::begin(frame.forward), std::end(frame.forward), view.forward);
    std::copy(std::begin(frame.right), std::end(frame.right), view.right);
    std::copy(std::begin(frame.up), std::end(frame.up), view.up);
    view.tanHalfWidth = frame.tanHalfWidth;
    view.tanHalfHeight = frame.tanHalfHeight;
    view.width = frame.viewport.width;
    view.height = frame.viewport.height;
    softsmoke::TileLists lists;
    lists.Build(view, frame.puffs.data(), frame.puffs.size());
    frame.tiles = {lists.Words(), lists.WordsPerTile(), lists.Columns(), lists.Rows(), lists.Bounds()};
}

} // namespace smoke_test
