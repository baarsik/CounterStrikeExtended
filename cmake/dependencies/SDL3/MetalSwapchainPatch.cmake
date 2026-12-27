# The pinned SDL 3.4.22 Metal backend exposes a non-null swapchain wrapper even
# when CAMetalLayer returns no drawable. Its submit path then presents nil.
# Release the previous drawable texture before waiting for another one, and
# leave the SDL output null when the layer cannot supply a drawable.
#
# The backend reads the swapchain size from the layer before it waits for a fence
# and a drawable. The main thread can resize the layer during those waits, while
# another thread acquires. Report the size of the texture that was returned.
#
# A window can also supply its own drawables through two window properties:
# "cse.metal.drawable_source", a function that takes the userdata in
# "cse.metal.drawable_source.userdata" and the window's CAMetalLayer and returns
# a retained CAMetalDrawable or null, without SDL calling nextDrawable itself.
set(metal_backend "${source_root}/SDL3-3.4.22/src/gpu/metal/SDL_gpu_metal.m")
file(READ "${metal_backend}" metal_source)

set(acquire_before [=[
        // Get the drawable and its underlying texture
        windowData->drawable = [windowData->layer nextDrawable];
        windowData->texture.handle = [windowData->drawable texture];

        // Set up presentation
]=])
set(acquire_after [=[
        // Release the previous drawable's texture before waiting for a new drawable.
        windowData->texture.handle = nil;
        windowData->drawable = CSE_METAL_NextDrawable(window, windowData->layer);
        if (windowData->drawable == nil) {
            return true;
        }
        windowData->texture.handle = [windowData->drawable texture];

        // CSE: the main thread can resize the layer during the waits above, so report this texture's own size.
        windowData->textureContainer.header.info.width = (Uint32)windowData->texture.handle.width;
        windowData->textureContainer.header.info.height = (Uint32)windowData->texture.handle.height;
        if (swapchainTextureWidth) {
            *swapchainTextureWidth = windowData->textureContainer.header.info.width;
        }
        if (swapchainTextureHeight) {
            *swapchainTextureHeight = windowData->textureContainer.header.info.height;
        }

        // Set up presentation
]=])
set(source_before [=[
static bool METAL_INTERNAL_AcquireSwapchainTexture(
]=])
set(source_after [=[
// CSE: return a drawable from the window's drawable source, or wait for the layer's next drawable.
typedef void *(*CSE_MetalDrawableSource)(void *userdata, void *layer);
static id<CAMetalDrawable> CSE_METAL_NextDrawable(SDL_Window *window, CAMetalLayer *layer)
{
    SDL_PropertiesID properties = SDL_GetWindowProperties(window);
    CSE_MetalDrawableSource source = (CSE_MetalDrawableSource)SDL_GetPointerProperty(
        properties, "cse.metal.drawable_source", NULL);
    if (source) {
        void *userdata = SDL_GetPointerProperty(properties, "cse.metal.drawable_source.userdata", NULL);
        return (__bridge_transfer id<CAMetalDrawable>)source(userdata, (__bridge void *)layer);
    }
    return [layer nextDrawable];
}

static bool METAL_INTERNAL_AcquireSwapchainTexture(
]=])

foreach(edit IN ITEMS acquire source)
  string(FIND "${metal_source}" "${${edit}_after}" after_offset)
  if(NOT after_offset EQUAL -1)
    continue()
  endif()
  string(FIND "${metal_source}" "${${edit}_before}" before_offset)
  if(before_offset EQUAL -1)
    message(FATAL_ERROR "Pinned SDL Metal ${edit} code no longer matches the qualified patch")
  endif()
  string(REPLACE "${${edit}_before}" "${${edit}_after}" metal_source "${metal_source}")
endforeach()
file(WRITE "${metal_backend}" "${metal_source}")
