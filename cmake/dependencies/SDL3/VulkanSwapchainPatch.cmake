# The pinned SDL 3.4.22 Vulkan backend expects window events and swapchain work on one thread.
# Here the event watch runs on the main thread while another thread acquires. The watch set the
# request to recreate the swapchain before the new size, and the backend cleared the request only
# after recreating, so it could build with the old size and then lose the request.
#
# Make the request and the size atomic. The watch writes the size first and the request last. The
# backend clears the request first and reads the size after that, so any size it misses, or reads
# only half of, has a request that is still set and recreates the swapchain once more.
#
# Set the request again whenever recreating fails or must be tried again. The old swapchain's
# textures and semaphores are already freed then. Upstream did not do this after an acquire found
# the swapchain outdated, and the next acquire used the freed swapchain data.
#
# Releasing a window freed its data before it removed the event watch, which uses them. Remove the watch first.
set(vulkan_backend "${source_root}/SDL3-3.4.22/src/gpu/vulkan/SDL_gpu_vulkan.c")
file(READ "${vulkan_backend}" vulkan_source)
set(vulkan_changed OFF)

set(fields_before [=[
    bool needsSwapchainRecreate;
    bool needsSurfaceRecreate;
    Uint32 swapchainCreateWidth;
    Uint32 swapchainCreateHeight;
]=])
set(fields_after [=[
    // CSE: the event watch writes the size and then the request on the main thread.
    SDL_AtomicInt needsSwapchainRecreate;
    bool needsSurfaceRecreate;
    SDL_AtomicInt swapchainCreateWidth;
    SDL_AtomicInt swapchainCreateHeight;
]=])
set(watch_before [=[
        data->needsSwapchainRecreate = true;
        data->swapchainCreateWidth = e->window.data1;
        data->swapchainCreateHeight = e->window.data2;
]=])
set(watch_after [=[
        SDL_SetAtomicInt(&data->swapchainCreateWidth, e->window.data1);
        SDL_SetAtomicInt(&data->swapchainCreateHeight, e->window.data2);
        SDL_SetAtomicInt(&data->needsSwapchainRecreate, 1);
]=])
set(claim_before [=[
        windowData->swapchainCreateWidth = w;
        windowData->swapchainCreateHeight = h;
]=])
set(claim_after [=[
        SDL_SetAtomicInt(&windowData->swapchainCreateWidth, w);
        SDL_SetAtomicInt(&windowData->swapchainCreateHeight, h);
]=])
set(size_before [=[
    windowData->width = SDL_clamp(
        windowData->swapchainCreateWidth,
        swapchainSupportDetails.capabilities.minImageExtent.width,
        swapchainSupportDetails.capabilities.maxImageExtent.width);
    windowData->height = SDL_clamp(windowData->swapchainCreateHeight,
]=])
set(size_after [=[
    // CSE: SDL_clamp evaluates its argument more than once, so read each size once.
    const Uint32 createWidth = (Uint32)SDL_GetAtomicInt(&windowData->swapchainCreateWidth);
    const Uint32 createHeight = (Uint32)SDL_GetAtomicInt(&windowData->swapchainCreateHeight);
    windowData->width = SDL_clamp(
        createWidth,
        swapchainSupportDetails.capabilities.minImageExtent.width,
        swapchainSupportDetails.capabilities.maxImageExtent.width);
    windowData->height = SDL_clamp(createHeight,
]=])
# VULKAN_INTERNAL_RecreateSwapchain clears the request instead; a new window starts without one.
set(created_before [=[
            CHECK_VULKAN_ERROR_AND_RETURN(vulkanResult, vkCreateSemaphore, false);
        }
    }

    windowData->needsSwapchainRecreate = false;
    return true;
}
]=])
set(created_after [=[
            CHECK_VULKAN_ERROR_AND_RETURN(vulkanResult, vkCreateSemaphore, false);
        }
    }

    return true;
}
]=])
set(recreate_before [=[
    Uint32 i;

    if (!VULKAN_Wait((SDL_GPURenderer *)renderer)) {
        return false;
    }

    for (i = 0; i < MAX_FRAMES_IN_FLIGHT; i += 1) {
        if (windowData->inFlightFences[i] != NULL) {
            VULKAN_ReleaseFence(
                (SDL_GPURenderer *)renderer,
]=])
set(recreate_after [=[
    Uint32 i;

    // CSE: cleared before the size is read, so that a request made from now on is kept.
    SDL_SetAtomicInt(&windowData->needsSwapchainRecreate, 0);

    if (!VULKAN_Wait((SDL_GPURenderer *)renderer)) {
        SDL_SetAtomicInt(&windowData->needsSwapchainRecreate, 1);
        return false;
    }

    for (i = 0; i < MAX_FRAMES_IN_FLIGHT; i += 1) {
        if (windowData->inFlightFences[i] != NULL) {
            VULKAN_ReleaseFence(
                (SDL_GPURenderer *)renderer,
]=])
set(result_before [=[
    return VULKAN_INTERNAL_CreateSwapchain(renderer, windowData);
}
]=])
set(result_after [=[
    const Uint32 result = VULKAN_INTERNAL_CreateSwapchain(renderer, windowData);
    if (result != true) {
        // CSE: failed or VULKAN_INTERNAL_TRY_AGAIN. The old swapchain's data is gone, so no acquire may use it.
        SDL_SetAtomicInt(&windowData->needsSwapchainRecreate, 1);
    }
    return result;
}
]=])
set(acquire_before [=[
    if (windowData->needsSwapchainRecreate) {
]=])
set(acquire_after [=[
    if (SDL_GetAtomicInt(&windowData->needsSwapchainRecreate)) {
]=])
set(release_before [=[
    if (windowData->refcount > 1) {
        --windowData->refcount;
        return;
    }

    VULKAN_Wait(driverData);
]=])
set(release_after [=[
    if (windowData->refcount > 1) {
        --windowData->refcount;
        return;
    }

    // CSE: first, since this waits for a running watch, which uses the window data on the main thread.
    SDL_RemoveWindowEventWatch(SDL_WINDOW_EVENT_WATCH_NORMAL, VULKAN_INTERNAL_OnWindowResize, window);

    VULKAN_Wait(driverData);
]=])
set(unwatch_before [=[
    SDL_ClearProperty(SDL_GetWindowProperties(window), WINDOW_PROPERTY_DATA);
    SDL_RemoveWindowEventWatch(SDL_WINDOW_EVENT_WATCH_NORMAL, VULKAN_INTERNAL_OnWindowResize, window);
}
]=])
set(unwatch_after [=[
    SDL_ClearProperty(SDL_GetWindowProperties(window), WINDOW_PROPERTY_DATA);
}
]=])

foreach(part IN ITEMS fields watch claim size created recreate result acquire release unwatch)
  string(FIND "${vulkan_source}" "${${part}_after}" after_offset)
  if(after_offset EQUAL -1)
    string(FIND "${vulkan_source}" "${${part}_before}" before_offset)
    string(FIND "${vulkan_source}" "${${part}_before}" last_offset REVERSE)
    if(before_offset EQUAL -1 OR NOT before_offset EQUAL last_offset)
      message(FATAL_ERROR "Pinned SDL Vulkan ${part} code no longer matches the qualified patch")
    endif()
    string(REPLACE "${${part}_before}" "${${part}_after}" vulkan_source "${vulkan_source}")
    set(vulkan_changed ON)
  endif()
endforeach()
# The remaining requests come from the thread that acquires and presents: same meaning, atomic store.
foreach(owner IN ITEMS "presentData->windowData" "windowData")
  string(REPLACE "${owner}->needsSwapchainRecreate = true;"
    "SDL_SetAtomicInt(&${owner}->needsSwapchainRecreate, 1);" vulkan_source "${vulkan_source}")
endforeach()
string(FIND "${vulkan_source}" "needsSwapchainRecreate = " plain_offset)
if(NOT plain_offset EQUAL -1)
  message(FATAL_ERROR "Pinned SDL Vulkan request code no longer matches the qualified patch")
endif()
# Written once every part has matched, so a mismatch leaves the source as it was.
if(vulkan_changed)
  file(WRITE "${vulkan_backend}" "${vulkan_source}")
endif()
