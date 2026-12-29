# The pinned SDL 3.4.22 asserts, on a debug device, when a multisample texture is bound as a sampler, because a
# sampler cannot filter one. SDL has no other way to bind a depth texture for reading: it refuses storage usage for
# depth formats. The backends create the multisample view that a per-sample load needs, and the shader never uses
# the sampler. Exempt depth formats in fragment shaders. The assertion stays for color textures, which have a
# storage usage, and for the other stages.
set(gpu_frontend "${source_root}/SDL3-3.4.22/src/gpu/SDL_gpu.c")
file(READ "${gpu_frontend}" gpu_source)

# The vertex stage has the same loop one level deeper, so the indentation makes this text unique.
set(sampler_before [=[
        for (Uint32 i = 0; i < num_bindings; i += 1) {
            TextureCommonHeader *texture_header = (TextureCommonHeader *)texture_sampler_bindings[i].texture;
            if (texture_header->info.sample_count > SDL_GPU_SAMPLECOUNT_1)
            {
                SDL_assert_release(!"Multisample textures cannot be bound as samplers!");
            }
        }

        for (Uint32 i = 0; i < num_bindings; i += 1) {
            ((RenderPass *)render_pass)->fragment_sampler_bound[first_slot + i] = true;
        }
]=])
set(sampler_after [=[
        for (Uint32 i = 0; i < num_bindings; i += 1) {
            TextureCommonHeader *texture_header = (TextureCommonHeader *)texture_sampler_bindings[i].texture;
            // CSE: a fragment shader loads the samples of a depth texture and leaves the sampler unused.
            if (texture_header->info.sample_count > SDL_GPU_SAMPLECOUNT_1 && !IsDepthFormat(texture_header->info.format))
            {
                SDL_assert_release(!"Multisample textures cannot be bound as samplers!");
            }
        }

        for (Uint32 i = 0; i < num_bindings; i += 1) {
            ((RenderPass *)render_pass)->fragment_sampler_bound[first_slot + i] = true;
        }
]=])

string(FIND "${gpu_source}" "${sampler_after}" after_offset)
if(after_offset EQUAL -1)
  string(FIND "${gpu_source}" "${sampler_before}" before_offset)
  string(FIND "${gpu_source}" "${sampler_before}" last_offset REVERSE)
  if(before_offset EQUAL -1 OR NOT before_offset EQUAL last_offset)
    message(FATAL_ERROR "Pinned SDL GPU fragment sampler code no longer matches the qualified patch")
  endif()
  string(REPLACE "${sampler_before}" "${sampler_after}" gpu_source "${gpu_source}")
  file(WRITE "${gpu_frontend}" "${gpu_source}")
endif()
