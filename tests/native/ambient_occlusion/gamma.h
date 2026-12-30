#pragma once

namespace occlusion_test {

// Uses the engine's own tables for these values of the console variables gamma and brightness.
void SetGamma(float gamma, float brightness);

// What the tables make of a texture, from 0 to 1, and of the light in a map file, from 0 to 255. Both give 0 to 1.
double TextureLevel(double texture);
double LightLevel(double stored);

} // namespace occlusion_test
