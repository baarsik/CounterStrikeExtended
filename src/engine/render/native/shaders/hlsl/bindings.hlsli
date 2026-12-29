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

// The type is Texture2DMS<float> or Texture2D<float> for the scene's depth and Texture3D<float4> for a volume. A shader
// that only calls Load leaves the sampler unused, but SDL still counts and binds textures and samplers in pairs.
#define CSE_TEXTURE_TYPED(type, name, index, set) \
    CSE_COMBINED type name : register(t##index, set); \
    CSE_COMBINED SamplerState name##Sampler : register(s##index, set)

#define CSE_TEXTURE(name, index, set) CSE_TEXTURE_TYPED(Texture2D<float4>, name, index, set)

#endif
