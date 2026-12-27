#include "radar_renderer_gpu_internal.h"
namespace cse {
namespace render {
RadarRendererGpu::Front::Front(GpuSession& owner, Impl& impl, std::uint64_t generation, RenderThread* renderThread) :
    session(owner), gpu(impl), epoch(generation), thread(renderThread) {}

bool RadarRendererGpu::Front::Threaded() const {
    return thread && thread->Started();
}

bool RadarRendererGpu::Front::InsideScene(int x, int y, int width, int height) const {
    const auto scene = session.Extent();
    return x >= 0 && y >= 0 && width > 0 && height > 0 &&
        std::uint64_t(x) + static_cast<unsigned>(width) <= scene.width &&
        std::uint64_t(y) + static_cast<unsigned>(height) <= scene.height;
}

void RadarRendererGpu::Front::Discard(std::vector<std::uint64_t> serials) {
    if (serials.empty()) {
        return;
    }
    if (!Threaded()) {
        gpu.Discard(serials);
        return;
    }
    thread->Post([this, serials = std::move(serials)]() {
        gpu.Discard(serials);
    });
}

TextureUse RadarRendererGpu::Front::Use(std::uint64_t serial, const Texture* texture) {
    TextureUse use;
    if (texture) {
        use.serial = serial;
        use.owned = texture->owned;
        use.identity = texture->identity;
        use.role = texture->role;
        use.object = texture->object.lock();
        use.palette = texture->palette;
    }
    return use;
}

CseRadarResult RadarRendererGpu::Front::Resolve(CseRadarTexture handle, Texture*& texture, bool allowNull) {
    texture = nullptr;
    if (!handle.rendererEpoch && !handle.serial) {
        return allowNull ? CSE_RADAR_OK : CSE_RADAR_INVALID_TEXTURE;
    }
    if (!handle.rendererEpoch || !handle.serial) {
        return CSE_RADAR_INVALID_TEXTURE;
    }
    if (handle.rendererEpoch != epoch) {
        return CSE_RADAR_STALE_EPOCH;
    }
    const auto found = textures.find(handle.serial);
    if (found == textures.end()) {
        return CSE_RADAR_INVALID_TEXTURE;
    }
    auto& resource = found->second;
    if (!resource.owned && textureSource && sourceState) {
        auto current = textureSource->Find(resource.identity & kMaximumGeneratedTextureName);
        if (!current || current->generation != resource.generation) {
            Discard({handle.serial});
            textures.erase(found);
            return CSE_RADAR_INVALID_TEXTURE;
        }
        auto palette = resource.palette;
        if (paletteSource && !current->levels.empty() &&
            current->levels.begin()->second->internal == InternalFormat::ColorIndex8) {
            palette = paletteSource(resource.identity);
        }
        const bool samePalette = palette == resource.palette ||
            (palette && resource.palette && *palette == *resource.palette);
        if (current != resource.object.lock() || !samePalette) {
            Discard({handle.serial});
            resource.object = std::move(current);
            resource.palette = std::move(palette);
        }
    }
    if (!resource.owned && resource.object.expired()) {
        Discard({handle.serial});
        textures.erase(found);
        return CSE_RADAR_INVALID_TEXTURE;
    }
    texture = &resource;
    return CSE_RADAR_OK;
}

void RadarRendererGpu::Front::RetireBorrowedTextures() {
    // Never require a successful upload or a query of an abandoned client handle to reclaim map resources.
    // Owned map images have an explicit ReleaseImage lifetime and are excluded from this sweep.
    std::vector<std::uint64_t> retired;
    for (const auto& entry : textures) {
        const auto& resource = entry.second;
        if (resource.owned) {
            continue;
        }
        const auto object = textureSource ? textureSource->Find(resource.identity & kMaximumGeneratedTextureName) :
            resource.object.lock();
        if (!object || object->generation != resource.generation) {
            retired.push_back(entry.first);
        }
    }
    if (retired.empty()) {
        return;
    }
    Discard(retired);
    for (const auto serial : retired) {
        textures.erase(serial);
    }
}
}
}
