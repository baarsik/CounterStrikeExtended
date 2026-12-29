#pragma once

#include <cstdint>
#include <string>

namespace smoke_test {

// Alpha of the two pictures of a smoke puff.
struct Sprite {
    static constexpr int Frames = 2;
    static constexpr int Size = 64;

    std::uint8_t pixels[Frames][Size][Size];

    // Bilinear, 0 to 1. u and v run from 0 to 1 over the whole picture.
    double Sample(int frame, double u, double v) const;
};

// The game's own picture belongs to Valve and is not part of this repository. This one is calculated: brightness and
// unevenness at each distance from the middle are those of sprites/gas_puff_01.spr, the pattern is our own noise.
Sprite MakeSprite();

// Reads a .spr file with two indexed frames of 64x64 pixels, to run the tests by hand with the picture of the game.
Sprite LoadSprite(const std::string& path);

} // namespace smoke_test
