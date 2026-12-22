// The radar image cut to its circle or square, and the ring around it.
#include "effect_types.h"
#include "../shared/radar_mask_shading.h"
#include "../shared/radar_shapes.h"

fragment float4 RadarMask(EffectVarying input [[stage_in]], constant EffectConstants& u [[buffer(0)]],
    texture2d<float> image [[texture(0)]], sampler sampling [[sampler(0)]]) {
    const float fromCenter = RegionDistance(input.screen, u.clip.xy, u.clip.w > 0.5f);
    const float mode = u.effectMode.x;
    float4 result;
    if (mode == kMaskRing) {
        result = RingShade(fromCenter, u.clip, u.effects, u.color, u.fade);
    } else {
        const float2 uv = input.triangleA.xy;
        result = image.sample(sampling, uv);
        if (u.effects.w != 0) {
            const float2 dx = dfdx(uv);
            // GL derivatives are bottom-origin. Preserve its signed four-sample rotation.
            const float2 dy = -dfdy(uv);
            result = SmoothAlpha(result,
                image.sample(sampling, uv - 0.125f * dx - 0.375f * dy),
                image.sample(sampling, uv + 0.375f * dx - 0.125f * dy),
                image.sample(sampling, uv - 0.375f * dx + 0.125f * dy),
                image.sample(sampling, uv + 0.125f * dx + 0.375f * dy));
        }
        result *= u.color;
        if (mode != kMaskPlain) {
            result = MapShade(result, fromCenter, mode, u.clip, u.effects, u.fade);
        }
    }
    if (!AlphaTest(result.a, u)) {
        discard_fragment();
    }
    return result;
}
