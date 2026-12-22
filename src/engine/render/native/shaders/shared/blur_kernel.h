#ifndef CSE_SHADER_BLUR_KERNEL_H
#define CSE_SHADER_BLUR_KERNEL_H

#include "shader_language.h"

// The Smoked panel's kernel: a nine-tap Gaussian folded into five filtered reads.
CSE_CONSTANT int kSmokedTapCount = 5;
CSE_CONSTANT float kSmokedWeights[5] = {0.2270270270f, 0.3162162162f, 0.3162162162f, 0.0702702703f, 0.0702702703f};
CSE_CONSTANT float kSmokedOffsets[5] = {0.0f, 1.3846153846f, -1.3846153846f, 3.2307692308f, -3.2307692308f};
CSE_CONSTANT float kSmokedSpread = 1.15f;

// The radar's Gaussian, with sigma 6. The night vision halo uses it too, and radar_renderer_gpu_nightvision.cpp
// asserts both values.
CSE_CONSTANT int kGaussianRadius = 16;
CSE_CONSTANT float kGaussianTwiceVariance = 72.0f;

float GaussianWeight(int offset) {
    return exp(-float(offset * offset) / kGaussianTwiceVariance);
}

#endif
