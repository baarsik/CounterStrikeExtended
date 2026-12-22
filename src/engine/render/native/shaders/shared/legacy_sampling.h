// Wrap and filter rules for the shaders that build GL_CLAMP from single texel reads.
#ifndef CSE_SHADER_LEGACY_SAMPLING_H
#define CSE_SHADER_LEGACY_SAMPLING_H

#include "shader_language.h"

CSE_CONSTANT uint kWrapRepeat = 0;
CSE_CONSTANT uint kWrapBorder = 1;

// Minification filters in GL order, without and with mip selection.
CSE_CONSTANT uint kFilterLinear = 1;
CSE_CONSTANT uint kFilterNearestMipNearest = 2;
CSE_CONSTANT uint kFilterLinearMipNearest = 3;
CSE_CONSTANT uint kFilterNearestMipLinear = 4;
CSE_CONSTANT uint kFilterLinearMipLinear = 5;

// sampling is the texture unit's entry of LegacyFragmentConstants.
bool BorderFilterIsLinear(float lod, float4 sampling) {
    const uint minification = uint(sampling.z);
    return lod <= 0.0f ? sampling.w == 1.0f : (minification == kFilterLinear ||
        minification == kFilterLinearMipNearest || minification == kFilterLinearMipLinear);
}

float BorderMipLevel(uint minification, float rectangle, float mipLod, uint levels) {
    const float lod = minification < kFilterNearestMipNearest || rectangle != 0.0f ? 0.0f : mipLod;
    return clamp(lod, 0.0f, float(levels - 1u));
}

bool BlendsMipLevels(uint minification) {
    return minification == kFilterNearestMipLinear || minification == kFilterLinearMipLinear;
}

// Number of reads along the longer axis of the pixel's footprint. anisotropy is the texture's limit.
uint BorderTapCount(float major, float minor, float anisotropy) {
    return uint(ceil(clamp(major / minor, 1.0f, max(1.0f, anisotropy))));
}

#endif
