# Four repairs of the pinned SDL 3.4.20 Direct3D 12 backend: descriptor heaps, failed swapchains, resizes
# from another thread and failures on another thread.
#
# Descriptor heaps. The backend copies the sampler and view tables of a draw into two
# shader-visible heaps of 2048 samplers and 65536 views, one table at a time. It replaces
# the heaps only when one is already full, and it always replaces both. That has two defects:
#   - 2048 is not a multiple of three, so with three samplers per draw the 683rd table
#     starts at descriptor 2046 and is written one descriptor past the end of the heap.
#   - A replacement in the middle of a draw leaves the tables already set for that draw,
#     and tables that were still valid from earlier draws, pointing into heaps that are
#     no longer bound.
# Reserve room for every table the draw can use before writing the first one, and mark
# all of them dirty when the heaps are replaced, so they are written to the new heaps.
# Compute passes keep the upstream behavior; the renderer has none.
#
# Failed swapchains. A new present mode destroys the swapchain and creates another, and a
# resize frees its textures and creates others. The texture count stays set meanwhile, and a
# creation sets it before it can fail. After a failure the window is still claimed, so releasing
# it frees the same textures again and releases a null swapchain. The process then crashes where
# the engine would have continued with another renderer. Count only the textures that exist.
#
# Resizes from another thread. The event watch requests a resize on the main thread while another
# thread acquires. The acquire cleared the request after resizing, so it lost a request that came in
# between. Make the flag atomic and clear it before resizing, and set it again when the resize fails.
# DXGI cannot give a minimized or empty window a useful size, and restoring the window need not send
# another size event. Keep the request then, and return no texture, which callers treat as a skipped frame.
# Releasing a window freed its data before it removed the event watch, which uses them. Remove the watch first.
#
# Failures on another thread. A submission whose command list cannot be closed, and a wait whose fence
# event cannot be set, returned with the submission lock held. The next submission or wait on any other
# thread then never returned, so a broken driver made the engine hang instead of reporting the error.
# Release the lock first.
set(d3d12_backend "${source_root}/SDL3-3.4.20/src/gpu/d3d12/SDL_gpu_d3d12.c")
file(READ "${d3d12_backend}" d3d12_source)
set(d3d12_changed OFF)

set(bind_before [=[
static void D3D12_INTERNAL_BindGraphicsResources(
    D3D12CommandBuffer *commandBuffer)
{
    D3D12GraphicsPipeline *graphicsPipeline = commandBuffer->currentGraphicsPipeline;

    /* Acquire GPU descriptor heaps if we haven't yet */
    if (commandBuffer->gpuDescriptorHeaps[0] == NULL) {
        D3D12_INTERNAL_SetGPUDescriptorHeaps(commandBuffer);
    }

]=])
set(bind_after [=[
// CSE: a draw's descriptor tables must all lie in the heaps that are bound when it executes.
static bool CSE_D3D12_DescriptorsFit(const D3D12DescriptorHeap *heap, Uint32 count)
{
    return count <= heap->maxDescriptors && heap->currentDescriptorIndex <= heap->maxDescriptors - count;
}

static void CSE_D3D12_ReserveGraphicsDescriptors(
    D3D12CommandBuffer *commandBuffer,
    const D3D12GraphicsPipeline *graphicsPipeline)
{
    const Uint32 samplerCount = graphicsPipeline->header.num_vertex_samplers +
                                graphicsPipeline->header.num_fragment_samplers;
    // Every sampler is paired with a texture view.
    const Uint32 viewCount = samplerCount +
                             graphicsPipeline->header.num_vertex_storage_textures +
                             graphicsPipeline->header.num_vertex_storage_buffers +
                             graphicsPipeline->header.num_fragment_storage_textures +
                             graphicsPipeline->header.num_fragment_storage_buffers;

    if (CSE_D3D12_DescriptorsFit(commandBuffer->gpuDescriptorHeaps[D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV], viewCount) &&
        CSE_D3D12_DescriptorsFit(commandBuffer->gpuDescriptorHeaps[D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER], samplerCount)) {
        return;
    }

    D3D12_INTERNAL_SetGPUDescriptorHeaps(commandBuffer);
    commandBuffer->needVertexSamplerBind = true;
    commandBuffer->needVertexStorageTextureBind = true;
    commandBuffer->needVertexStorageBufferBind = true;
    commandBuffer->needFragmentSamplerBind = true;
    commandBuffer->needFragmentStorageTextureBind = true;
    commandBuffer->needFragmentStorageBufferBind = true;
}

static void D3D12_INTERNAL_BindGraphicsResources(
    D3D12CommandBuffer *commandBuffer)
{
    D3D12GraphicsPipeline *graphicsPipeline = commandBuffer->currentGraphicsPipeline;

    /* Acquire GPU descriptor heaps if we haven't yet */
    if (commandBuffer->gpuDescriptorHeaps[0] == NULL) {
        D3D12_INTERNAL_SetGPUDescriptorHeaps(commandBuffer);
    }
    CSE_D3D12_ReserveGraphicsDescriptors(commandBuffer, graphicsPipeline);

]=])
# The reservation is only correct while these upstream parts keep their shape: which heaps a replacement
# touches, when a table write replaces them, and which tables a draw writes.
set(required_replace [=[
    commandBuffer->gpuDescriptorHeaps[0] = viewHeap;
    commandBuffer->gpuDescriptorHeaps[1] = samplerHeap;
]=])
set(required_overflow [=[
    if (commandBuffer->gpuDescriptorHeaps[heapType]->currentDescriptorIndex >= commandBuffer->gpuDescriptorHeaps[heapType]->maxDescriptors) {
        D3D12_INTERNAL_SetGPUDescriptorHeaps(commandBuffer);
    }
]=])
set(required_tables [=[
    // Mark that bindings are needed
    d3d12CommandBuffer->needVertexSamplerBind = true;
    d3d12CommandBuffer->needVertexStorageTextureBind = true;
    d3d12CommandBuffer->needVertexStorageBufferBind = true;
    d3d12CommandBuffer->needFragmentSamplerBind = true;
    d3d12CommandBuffer->needFragmentStorageTextureBind = true;
    d3d12CommandBuffer->needFragmentStorageBufferBind = true;

]=])
foreach(part IN ITEMS replace overflow tables)
  string(FIND "${d3d12_source}" "${required_${part}}" part_offset)
  if(part_offset EQUAL -1)
    message(FATAL_ERROR "Pinned SDL Direct3D 12 descriptor ${part} code no longer matches the qualified patch")
  endif()
endforeach()

# Resizing and destroying a swapchain.
set(teardown_before [=[
static bool D3D12_INTERNAL_ResizeSwapchain(
    D3D12Renderer *renderer,
    D3D12WindowData *windowData)
{
    // Wait so we don't release in-flight views
    D3D12_Wait((SDL_GPURenderer *)renderer);

    // Release views and clean up
    for (Uint32 i = 0; i < windowData->swapchainTextureCount; i += 1) {
        D3D12_INTERNAL_ReleaseStagingDescriptorHandle(
            &windowData->textureContainers[i].activeTexture->srvHandle);
        D3D12_INTERNAL_ReleaseStagingDescriptorHandle(
            &windowData->textureContainers[i].activeTexture->subresources[0].rtvHandles[0]);

        SDL_free(windowData->textureContainers[i].activeTexture->subresources[0].rtvHandles);
        SDL_free(windowData->textureContainers[i].activeTexture->subresources);
        SDL_free(windowData->textureContainers[i].activeTexture);
        SDL_free(windowData->textureContainers[i].textures);
    }

    // Resize the swapchain
    HRESULT res = IDXGISwapChain_ResizeBuffers(
        windowData->swapchain,
        0, // Keep buffer count the same
        0, // use client window width
        0, // use client window height
        DXGI_FORMAT_UNKNOWN, // Keep the old format
        renderer->supportsTearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0);
    CHECK_D3D12_ERROR_AND_RETURN("Could not resize swapchain buffers", false);

    // Create texture object for the swapchain
    for (Uint32 i = 0; i < windowData->swapchainTextureCount; i += 1) {
        if (!D3D12_INTERNAL_InitializeSwapchainTexture(
                renderer,
                windowData->swapchain,
                windowData->swapchainComposition,
                i,
                &windowData->textureContainers[i])) {
            return false;
        }
    }

    DXGI_SWAP_CHAIN_DESC1 swapchainDesc;
    IDXGISwapChain3_GetDesc1(windowData->swapchain, &swapchainDesc);
    CHECK_D3D12_ERROR_AND_RETURN("Failed to retrieve swapchain descriptor!", false);

    windowData->width = swapchainDesc.Width;
    windowData->height = swapchainDesc.Height;
    windowData->needsSwapchainRecreate = false;
    return true;
}

static void D3D12_INTERNAL_DestroySwapchain(
    D3D12Renderer *renderer,
    D3D12WindowData *windowData)
{
    // Release views and clean up
    for (Uint32 i = 0; i < windowData->swapchainTextureCount; i += 1) {
        D3D12_INTERNAL_ReleaseStagingDescriptorHandle(
            &windowData->textureContainers[i].activeTexture->srvHandle);
        D3D12_INTERNAL_ReleaseStagingDescriptorHandle(
            &windowData->textureContainers[i].activeTexture->subresources[0].rtvHandles[0]);

        SDL_free(windowData->textureContainers[i].activeTexture->subresources[0].rtvHandles);
        SDL_free(windowData->textureContainers[i].activeTexture->subresources);
        SDL_free(windowData->textureContainers[i].activeTexture);
        SDL_free(windowData->textureContainers[i].textures);
    }

    IDXGISwapChain_Release(windowData->swapchain);
    windowData->swapchain = NULL;
}

]=])
set(teardown_after [=[
static bool D3D12_INTERNAL_ResizeSwapchain(
    D3D12Renderer *renderer,
    D3D12WindowData *windowData)
{
    // Wait so we don't release in-flight views
    D3D12_Wait((SDL_GPURenderer *)renderer);

    // Release views and clean up
    for (Uint32 i = 0; i < windowData->swapchainTextureCount; i += 1) {
        D3D12_INTERNAL_ReleaseStagingDescriptorHandle(
            &windowData->textureContainers[i].activeTexture->srvHandle);
        D3D12_INTERNAL_ReleaseStagingDescriptorHandle(
            &windowData->textureContainers[i].activeTexture->subresources[0].rtvHandles[0]);

        SDL_free(windowData->textureContainers[i].activeTexture->subresources[0].rtvHandles);
        SDL_free(windowData->textureContainers[i].activeTexture->subresources);
        SDL_free(windowData->textureContainers[i].activeTexture);
        SDL_free(windowData->textureContainers[i].textures);
    }
    // CSE: count only the textures that exist, so that a failure leaves none to free again.
    windowData->swapchainTextureCount = 0;

    // Resize the swapchain
    HRESULT res = IDXGISwapChain_ResizeBuffers(
        windowData->swapchain,
        0, // Keep buffer count the same
        0, // use client window width
        0, // use client window height
        DXGI_FORMAT_UNKNOWN, // Keep the old format
        renderer->supportsTearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0);
    CHECK_D3D12_ERROR_AND_RETURN("Could not resize swapchain buffers", false);

    // Create texture object for the swapchain
    // CSE: the buffer count that D3D12_INTERNAL_CreateSwapchain chose, also when an earlier resize failed.
    const Uint32 textureCount = SDL_clamp(renderer->allowedFramesInFlight, 2, 3);
    for (Uint32 i = 0; i < textureCount; i += 1) {
        if (!D3D12_INTERNAL_InitializeSwapchainTexture(
                renderer,
                windowData->swapchain,
                windowData->swapchainComposition,
                i,
                &windowData->textureContainers[i])) {
            return false;
        }
        windowData->swapchainTextureCount = i + 1;
    }

    DXGI_SWAP_CHAIN_DESC1 swapchainDesc;
    IDXGISwapChain3_GetDesc1(windowData->swapchain, &swapchainDesc);
    CHECK_D3D12_ERROR_AND_RETURN("Failed to retrieve swapchain descriptor!", false);

    windowData->width = swapchainDesc.Width;
    windowData->height = swapchainDesc.Height;
    return true;
}

static void D3D12_INTERNAL_DestroySwapchain(
    D3D12Renderer *renderer,
    D3D12WindowData *windowData)
{
    // Release views and clean up
    for (Uint32 i = 0; i < windowData->swapchainTextureCount; i += 1) {
        D3D12_INTERNAL_ReleaseStagingDescriptorHandle(
            &windowData->textureContainers[i].activeTexture->srvHandle);
        D3D12_INTERNAL_ReleaseStagingDescriptorHandle(
            &windowData->textureContainers[i].activeTexture->subresources[0].rtvHandles[0]);

        SDL_free(windowData->textureContainers[i].activeTexture->subresources[0].rtvHandles);
        SDL_free(windowData->textureContainers[i].activeTexture->subresources);
        SDL_free(windowData->textureContainers[i].activeTexture);
        SDL_free(windowData->textureContainers[i].textures);
    }
    // CSE: a failed creation or resize leaves the window claimed, so this can run again.
    windowData->swapchainTextureCount = 0;

    if (windowData->swapchain != NULL) {
        IDXGISwapChain_Release(windowData->swapchain);
        windowData->swapchain = NULL;
    }
}

]=])
# Creating a swapchain: the buffer count, its use, and the textures.
set(count_before [=[
    // Min swapchain image count is 2
    windowData->swapchainTextureCount = SDL_clamp(renderer->allowedFramesInFlight, 2, 3);

    // Initialize the swapchain buffer descriptor
]=])
set(count_after [=[
    // Min swapchain image count is 2
    const Uint32 textureCount = SDL_clamp(renderer->allowedFramesInFlight, 2, 3);

    // Initialize the swapchain buffer descriptor
]=])
set(buffers_before [=[
    swapchainDesc.BufferCount = windowData->swapchainTextureCount;
]=])
set(buffers_after [=[
    swapchainDesc.BufferCount = textureCount;
]=])
set(textures_before [=[
    for (Uint32 i = 0; i < windowData->swapchainTextureCount; i += 1) {
        if (!D3D12_INTERNAL_InitializeSwapchainTexture(
                renderer,
                swapchain3,
                swapchainComposition,
                i,
                &windowData->textureContainers[i])) {
            IDXGISwapChain3_Release(swapchain3);
            return false;
        }
    }

]=])
set(textures_after [=[
    for (Uint32 i = 0; i < textureCount; i += 1) {
        if (!D3D12_INTERNAL_InitializeSwapchainTexture(
                renderer,
                swapchain3,
                swapchainComposition,
                i,
                &windowData->textureContainers[i])) {
            // CSE: also frees the textures already created, and forgets the swapchain.
            D3D12_INTERNAL_DestroySwapchain(renderer, windowData);
            return false;
        }
        windowData->swapchainTextureCount = i + 1;
    }

]=])

# The resize request: its declaration, the event watch, the Xbox resize and the acquire.
set(flag_before [=[
    bool needsSwapchainRecreate;
} D3D12WindowData;
]=])
set(flag_after [=[
    SDL_AtomicInt needsSwapchainRecreate; // CSE: the event watch sets it on the main thread
} D3D12WindowData;
]=])
set(watch_before [=[
        data->needsSwapchainRecreate = true;
]=])
set(watch_after [=[
        SDL_SetAtomicInt(&data->needsSwapchainRecreate, 1);
]=])
set(xbox_before [=[
        windowData->present_mode);

    windowData->needsSwapchainRecreate = false;
    return true;
]=])
set(xbox_after [=[
        windowData->present_mode);

    return true;
]=])
set(helper_before [=[
static bool D3D12_INTERNAL_AcquireSwapchainTexture(
]=])
set(helper_after [=[
// CSE: a minimized or empty window has no client size to give the swapchain.
static bool CSE_D3D12_WindowIsEmpty(SDL_Window *window)
{
#if defined(_WIN32) && !(defined(SDL_PLATFORM_XBOXONE) || defined(SDL_PLATFORM_XBOXSERIES))
    HWND hwnd = (HWND)SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
    RECT client;
    return IsIconic(hwnd) || !GetClientRect(hwnd, &client) || IsRectEmpty(&client);
#else
    (void)window;
    return false;
#endif
}

static bool D3D12_INTERNAL_AcquireSwapchainTexture(
]=])
set(acquire_before [=[
    if (windowData->needsSwapchainRecreate) {
        if (!D3D12_INTERNAL_ResizeSwapchain(renderer, windowData)) {
            return false;
        }
    }
]=])
set(acquire_after [=[
    if (SDL_GetAtomicInt(&windowData->needsSwapchainRecreate)) {
        if (CSE_D3D12_WindowIsEmpty(window)) {
            // CSE: not an error; the request stays set until the window has a size again.
            return true;
        }
        // CSE: cleared before the resize reads the client size, so that a later request is kept.
        SDL_SetAtomicInt(&windowData->needsSwapchainRecreate, 0);
        if (!D3D12_INTERNAL_ResizeSwapchain(renderer, windowData)) {
            SDL_SetAtomicInt(&windowData->needsSwapchainRecreate, 1);
            return false;
        }
        if (CSE_D3D12_WindowIsEmpty(window)) {
            // CSE: minimized while resizing, so the new size may be meaningless.
            SDL_SetAtomicInt(&windowData->needsSwapchainRecreate, 1);
            return true;
        }
    }
]=])
set(release_before [=[
    if (windowData->refcount > 1) {
        --windowData->refcount;
        return;
    }

    D3D12_Wait(driverData);
]=])
set(release_after [=[
    if (windowData->refcount > 1) {
        --windowData->refcount;
        return;
    }

    // CSE: first, since this waits for a running watch, which uses the window data on the main thread.
    SDL_RemoveWindowEventWatch(SDL_WINDOW_EVENT_WATCH_NORMAL, D3D12_INTERNAL_OnWindowResize, window);

    D3D12_Wait(driverData);
]=])
set(unwatch_before [=[
    SDL_ClearProperty(SDL_GetWindowProperties(window), WINDOW_PROPERTY_DATA);
    SDL_RemoveWindowEventWatch(SDL_WINDOW_EVENT_WATCH_NORMAL, D3D12_INTERNAL_OnWindowResize, window);
}
]=])
set(unwatch_after [=[
    SDL_ClearProperty(SDL_GetWindowProperties(window), WINDOW_PROPERTY_DATA);
}
]=])

# The submission lock in failed submissions and waits.
set(close_before [=[
    res = ID3D12GraphicsCommandList_Close(d3d12CommandBuffer->graphicsCommandList);
#if !(defined(SDL_PLATFORM_XBOXONE) || defined(SDL_PLATFORM_XBOXSERIES))
    D3D12_INTERNAL_DrainInfoQueueMessages(renderer);
#endif
    CHECK_D3D12_ERROR_AND_RETURN("Failed to close command list!", false);

    res = ID3D12GraphicsCommandList_QueryInterface(
]=])
set(close_after [=[
    res = ID3D12GraphicsCommandList_Close(d3d12CommandBuffer->graphicsCommandList);
#if !(defined(SDL_PLATFORM_XBOXONE) || defined(SDL_PLATFORM_XBOXSERIES))
    D3D12_INTERNAL_DrainInfoQueueMessages(renderer);
#endif
    if (FAILED(res)) {
        SDL_UnlockMutex(renderer->submitLock); // CSE: also after a failure
        CHECK_D3D12_ERROR_AND_RETURN("Failed to close command list!", false);
    }

    res = ID3D12GraphicsCommandList_QueryInterface(
]=])
set(idle_before [=[
                fence->event);
            CHECK_D3D12_ERROR_AND_RETURN("Setting fence event failed", false);
]=])
set(idle_after [=[
                fence->event);
            if (FAILED(res)) {
                SDL_UnlockMutex(renderer->submitLock); // CSE: also after a failure
                CHECK_D3D12_ERROR_AND_RETURN("Setting fence event failed", false);
            }
]=])
set(fences_before [=[
            fence->event);
        CHECK_D3D12_ERROR_AND_RETURN("Setting fence event failed", false);

        events[i] = fence->event;
]=])
set(fences_after [=[
            fence->event);
        if (FAILED(res)) {
            SDL_UnlockMutex(renderer->submitLock); // CSE: also after a failure
            CHECK_D3D12_ERROR_AND_RETURN("Setting fence event failed", false);
        }

        events[i] = fence->event;
]=])

foreach(part IN ITEMS bind teardown count buffers textures flag watch xbox helper acquire release unwatch
    close idle fences)
  string(FIND "${d3d12_source}" "${${part}_after}" after_offset)
  if(after_offset EQUAL -1)
    string(FIND "${d3d12_source}" "${${part}_before}" before_offset)
    string(FIND "${d3d12_source}" "${${part}_before}" last_offset REVERSE)
    if(before_offset EQUAL -1 OR NOT before_offset EQUAL last_offset)
      message(FATAL_ERROR "Pinned SDL Direct3D 12 ${part} code no longer matches the qualified patch")
    endif()
    string(REPLACE "${${part}_before}" "${${part}_after}" d3d12_source "${d3d12_source}")
    set(d3d12_changed ON)
  endif()
endforeach()
# Written once every part has matched, so a mismatch leaves the source as it was.
if(d3d12_changed)
  file(WRITE "${d3d12_backend}" "${d3d12_source}")
endif()
