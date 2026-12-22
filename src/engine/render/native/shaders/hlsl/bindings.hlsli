// SDL_GPU's resource bindings: vertex textures in space0 and uniforms in b0 space1, fragment textures in space2 and
// uniforms in b0 space3. SPIR-V takes the space as the descriptor set and needs each texture combined with its
// sampler. fxc does not know the [[vk]] attributes.
#ifndef CSE_SHADER_BINDINGS_HLSLI
#define CSE_SHADER_BINDINGS_HLSLI

#ifdef __spirv__
#define CSE_LOCATION(index) [[vk::location(index)]]
#define CSE_COMBINED [[vk::combinedImageSampler]]
#else
#define CSE_LOCATION(index)
#define CSE_COMBINED
#endif

#define CSE_TEXTURE(name, index, set) \
    CSE_COMBINED Texture2D<float4> name : register(t##index, set); \
    CSE_COMBINED SamplerState name##Sampler : register(s##index, set)

#endif
