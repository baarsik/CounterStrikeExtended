#include "metal_drawable.h"
#include <SDL3/SDL_video.h>
#import <AppKit/AppKit.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace cse {
namespace render {
namespace {
NSWindow* FindNativeWindow(SDL_Window* window) {
    const auto properties = SDL_GetWindowProperties(window);
    return (__bridge NSWindow*)SDL_GetPointerProperty(properties, SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr);
}

CAMetalLayer* FindMetalDrawableLayer(SDL_Window* window) {
    auto* nativeWindow = FindNativeWindow(window);
    CAMetalLayer* drawableLayer = nil;
    // The pinned SDL Metal driver adds its swapchain view directly to the content view.
    for (NSView* view in nativeWindow.contentView.subviews) {
        if ([view.layer isKindOfClass:CAMetalLayer.class]) {
            if (drawableLayer) {
                return nil;
            }
            drawableLayer = (CAMetalLayer*)view.layer;
        }
    }
    return drawableLayer;
}
}

int MetalDrawableCount(SDL_Window* window) {
    @autoreleasepool {
        return static_cast<int>(FindMetalDrawableLayer(window).maximumDrawableCount);
    }
}

bool SetMetalDrawableCount(SDL_Window* window, int count) {
    @autoreleasepool {
        auto* layer = FindMetalDrawableLayer(window);
        if (!layer) {
            return false;
        }
        layer.maximumDrawableCount = static_cast<NSUInteger>(count);
        return true;
    }
}

bool QueryMetalWindowVisibility(SDL_Window* window, MetalWindowVisibility& visibility) {
    @autoreleasepool {
        auto* nativeWindow = FindNativeWindow(window);
        if (!nativeWindow) {
            return false;
        }
        visibility.visible = nativeWindow.isVisible;
        visibility.miniaturized = nativeWindow.isMiniaturized;
        visibility.occlusionVisible = (nativeWindow.occlusionState & NSWindowOcclusionStateVisible) != 0;
        return true;
    }
}

namespace {
constexpr const char* kDrawableSourceProperty = "cse.metal.drawable_source";
constexpr const char* kDrawableSourceUserdataProperty = "cse.metal.drawable_source.userdata";
// nextDrawable returns nil at once for a layer without pixels; wait before asking again.
constexpr auto kMissRetryDelay = std::chrono::milliseconds(5);
}

struct MetalDrawableSource::Impl {
    SDL_Window* window = nullptr;
    CAMetalLayer* layer = nil;
    std::mutex mutex;
    std::condition_variable wake;
    id<CAMetalDrawable> ready = nil;
    bool prefetching = false;
    bool stopping = false;
    std::atomic<std::uint64_t> consecutiveMisses{0};
    std::atomic<std::uint64_t> helperMisses{0};
    std::thread thread;

    // The helper thread keeps one drawable ready while prefetching. A drawable released without
    // presentation returns to the layer's pool.
    void Run() {
        for (;;) {
            {
                std::unique_lock<std::mutex> lock(mutex);
                wake.wait(lock, [this]() {
                    return stopping || (prefetching && ready == nil);
                });
                if (stopping) {
                    return;
                }
            }
            id<CAMetalDrawable> drawable = nil;
            @autoreleasepool {
                drawable = [layer nextDrawable];
            }
            std::unique_lock<std::mutex> lock(mutex);
            if (!drawable) {
                ++consecutiveMisses;
                ++helperMisses;
                wake.wait_for(lock, kMissRetryDelay, [this]() {
                    return stopping;
                });
                continue;
            }
            consecutiveMisses = 0;
            if (!stopping && prefetching) {
                ready = drawable;
            }
        }
    }

    // Called by the patched SDL Metal backend on the acquiring thread; returns a retained drawable or null.
    static void* NextDrawable(void* userdata, void* layerPointer) {
        auto* impl = static_cast<Impl*>(userdata);
        auto* layer = (__bridge CAMetalLayer*)layerPointer;
        id<CAMetalDrawable> drawable = nil;
        bool prefetched = false;
        {
            std::lock_guard<std::mutex> lock(impl->mutex);
            if (impl->prefetching && layer == impl->layer) {
                prefetched = true;
                drawable = impl->ready;
                impl->ready = nil;
            }
        }
        if (!prefetched) {
            @autoreleasepool {
                drawable = [layer nextDrawable];
            }
            if (drawable) {
                impl->consecutiveMisses = 0;
            } else {
                ++impl->consecutiveMisses;
            }
            return (__bridge_retained void*)drawable;
        }
        if (!drawable) {
            return nullptr;
        }
        impl->wake.notify_one();
        const CGSize size = layer.drawableSize;
        if (drawable.texture.width != static_cast<NSUInteger>(size.width) ||
            drawable.texture.height != static_cast<NSUInteger>(size.height)) {
            // The window resized after the helper acquired it; skip this frame and let the helper acquire again.
            return nullptr;
        }
        return (__bridge_retained void*)drawable;
    }
};

MetalDrawableSource::MetalDrawableSource(SDL_Window* window) : impl_(std::make_unique<Impl>()) {
    @autoreleasepool {
        impl_->layer = FindMetalDrawableLayer(window);
    }
    if (!impl_->layer) {
        return;
    }
    impl_->window = window;
    impl_->thread = std::thread([impl = impl_.get()]() {
        impl->Run();
    });
    const auto properties = SDL_GetWindowProperties(window);
    SDL_SetPointerProperty(properties, kDrawableSourceUserdataProperty, impl_.get());
    SDL_SetPointerProperty(properties, kDrawableSourceProperty, reinterpret_cast<void*>(&Impl::NextDrawable));
}

MetalDrawableSource::~MetalDrawableSource() {
    if (!impl_->window) {
        return;
    }
    // Detach from SDL first, so no acquisition reaches the source while it stops.
    const auto properties = SDL_GetWindowProperties(impl_->window);
    SDL_ClearProperty(properties, kDrawableSourceProperty);
    SDL_ClearProperty(properties, kDrawableSourceUserdataProperty);
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->stopping = true;
        impl_->ready = nil;
    }
    impl_->wake.notify_all();
    // A helper waiting in nextDrawable returns within the layer's one-second drawable timeout.
    impl_->thread.join();
}

void MetalDrawableSource::SetPrefetching(bool prefetching) {
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (impl_->prefetching == prefetching) {
            return;
        }
        impl_->prefetching = prefetching;
        impl_->ready = nil;
    }
    impl_->wake.notify_all();
}

bool MetalDrawableSource::Prefetching() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->window && impl_->prefetching;
}

std::uint64_t MetalDrawableSource::ConsecutiveMisses() const {
    return impl_->consecutiveMisses;
}

std::uint64_t MetalDrawableSource::HelperMisses() const {
    return impl_->helperMisses;
}
}
}
