// The radar image cut to its circle or square, and the ring around it.
#include "effect_types.hlsli"
#include "../shared/radar_mask_shading.h"
#include "../shared/radar_shapes.h"

CSE_TEXTURE(Image, 0, space2);

float4 RadarMask(EffectVarying input) : SV_Target0 {
    const float fromCenter = RegionDistance(input.screen, u.clip.xy, u.clip.w > 0.5f);
    const float mode = u.effectMode.x;
    float4 result;
    // The branches around the texture reads depend on uniforms alone, so implicit derivatives stay defined.
    [branch]
    if (mode == kMaskRing) {
        result = RingShade(fromCenter, u.clip, u.effects, u.color, u.fade);
    } else {
        const float2 uv = input.triangleA.xy;
        result = Image.Sample(ImageSampler, uv);
        [branch]
        if (u.effects.w != 0.0f) {
            const float2 dx = ddx(uv);
            // GL derivatives are bottom-origin. Preserve its signed four-sample rotation.
            const float2 dy = -ddy(uv);
            result = SmoothAlpha(result,
                Image.Sample(ImageSampler, uv - 0.125f * dx - 0.375f * dy),
                Image.Sample(ImageSampler, uv + 0.375f * dx - 0.125f * dy),
                Image.Sample(ImageSampler, uv - 0.375f * dx + 0.125f * dy),
                Image.Sample(ImageSampler, uv + 0.125f * dx + 0.375f * dy));
        }
        result *= u.color;
        if (mode != kMaskPlain) {
            result = MapShade(result, fromCenter, mode, u.clip, u.effects, u.fade);
        }
    }
    DiscardFailedAlpha(result.a);
    return result;
}
