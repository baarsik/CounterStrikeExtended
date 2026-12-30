#include "legacy_texture.h"
#include "capture_allocation.h"
#include <algorithm>
#include <cstring>
#include <cmath>
#include <limits>

namespace cse {
namespace render {
namespace {

constexpr std::uint8_t kOpaqueComponent = std::numeric_limits<std::uint8_t>::max();
constexpr std::size_t kRgbaTexelBytes = 4;

bool TargetValid(TextureTarget target) {
    return target == TextureTarget::Texture2D || target == TextureTarget::Rectangle;
}

std::uint32_t Name(const LegacyState& state, TextureTarget target) {
    const auto& unit = state.textures[state.ActiveTexture()];
    return target == TextureTarget::Texture2D ? unit.texture2D : unit.textureRectangle;
}

std::size_t Components(PixelFormat format) {
    switch (format) {
    case PixelFormat::RGBA:
    case PixelFormat::BGRA:
    case PixelFormat::RGB10A2:
        return 4;
    case PixelFormat::RGB:
        return 3;
    case PixelFormat::LuminanceAlpha:
        return 2;
    case PixelFormat::Luminance:
    case PixelFormat::Alpha:
    case PixelFormat::ColorIndex:
        return 1;
    }
    return 0;
}

bool MultiplySize(std::size_t left, std::size_t right, std::size_t& result) {
    if (right != 0 && left > std::numeric_limits<std::size_t>::max() / right) {
        return false;
    }
    result = left * right;
    return true;
}

bool Layout(const TextureUpload& upload, const PixelStoreState& unpack, std::size_t& stride,
    std::size_t& extent) {
    const auto components = Components(upload.format);
    if (!components || unpack.unpackRowLength < 0 || (unpack.unpackAlignment != 1 &&
        unpack.unpackAlignment != 2 && unpack.unpackAlignment != 4 && unpack.unpackAlignment != 8)) {
        return false;
    }
    const auto row = static_cast<std::size_t>(unpack.unpackRowLength ? unpack.unpackRowLength : upload.width);
    std::size_t bytes = 0;
    const auto alignment = static_cast<std::size_t>(unpack.unpackAlignment);
    if (!MultiplySize(row, components, bytes) || bytes > std::numeric_limits<std::size_t>::max() - alignment + 1) {
        return false;
    }
    stride = (bytes + alignment - 1) / alignment * alignment;
    if (upload.width == 0 || upload.height == 0) {
        extent = 0;
        return true;
    }
    std::size_t last = 0;
    if (!MultiplySize(static_cast<std::size_t>(upload.height - 1), stride, extent) ||
        !MultiplySize(static_cast<std::size_t>(upload.width), components, last) ||
        last > std::numeric_limits<std::size_t>::max() - extent) {
        return false;
    }
    extent += last;
    return true;
}

std::array<std::uint8_t, 4> Decode(const std::uint8_t* source, PixelFormat format) {
    switch (format) {
    case PixelFormat::RGBA:
        return {{source[0], source[1], source[2], source[3]}};
    case PixelFormat::BGRA:
        return {{source[2], source[1], source[0], source[3]}};
    case PixelFormat::RGB:
        return {{source[0], source[1], source[2], kOpaqueComponent}};
    case PixelFormat::Luminance:
        return {{source[0], source[0], source[0], kOpaqueComponent}};
    case PixelFormat::Alpha:
        return {{0, 0, 0, source[0]}};
    case PixelFormat::LuminanceAlpha:
        return {{source[0], source[0], source[0], source[1]}};
    case PixelFormat::ColorIndex:
    case PixelFormat::RGB10A2:
        return {{0, 0, 0, 0}};
    }
    return {{0, 0, 0, 0}};
}

// Converts a row of BGRA texels to RGBA. Word operations let the compiler vectorize the row.
void SwapRedBlue(const std::uint8_t* __restrict source, std::uint8_t* __restrict destination, int texels) {
    constexpr std::uint32_t kGreenAlpha = 0xff00ff00u;
    constexpr std::uint32_t kLowByte = 0xffu;
    constexpr unsigned kRedBlueShift = 16;
    for (int texel = 0; texel < texels; ++texel) {
        std::uint32_t value;
        std::memcpy(&value, source + static_cast<std::size_t>(texel) * kRgbaTexelBytes, sizeof(value));
        value = (value & kGreenAlpha) | ((value >> kRedBlueShift) & kLowByte) | ((value & kLowByte) << kRedBlueShift);
        std::memcpy(destination + static_cast<std::size_t>(texel) * kRgbaTexelBytes, &value, sizeof(value));
    }
}

// True when StoreComponents leaves decoded RGBA components unchanged.
bool StoresComponentsUnchanged(InternalFormat internal) {
    return internal == InternalFormat::RGBA8 || internal == InternalFormat::RGBA ||
        internal == InternalFormat::RGB5A1 || internal == InternalFormat::RGBA4;
}

void StoreComponents(std::array<std::uint8_t, 4>& value, InternalFormat internal) {
    if (internal == InternalFormat::RGB8 || internal == InternalFormat::RGB5 || internal == InternalFormat::RGB) {
        value[3] = kOpaqueComponent;
    } else if (internal == InternalFormat::Alpha8 || internal == InternalFormat::Alpha) {
        value[0] = value[1] = value[2] = kOpaqueComponent;
    } else if (internal == InternalFormat::Luminance8 || internal == InternalFormat::Intensity8 ||
        internal == InternalFormat::Luminance || internal == InternalFormat::Intensity) {
        value[1] = value[2] = value[0];
        value[3] = internal == InternalFormat::Intensity8 || internal == InternalFormat::Intensity ?
            value[0] : kOpaqueComponent;
    }
}

}

TextureStore::TextureStore(std::size_t storageLimit, std::size_t namesLimit)
    : storage_((BeforeCaptureAllocation(CaptureAllocationSite::RecorderConstruction), std::make_shared<Storage>())),
      namesLimit_(namesLimit) {
    storage_->limit = storageLimit;
    for (std::size_t index = 0; index < defaults_.size(); ++index) {
        BeforeCaptureAllocation(CaptureAllocationSite::TextureObjectVersion);
        auto object = std::make_shared<TextureObject>();
        object->target = static_cast<TextureTarget>(index);
        if (object->target == TextureTarget::Rectangle) {
            object->sampler.minification = Filter::Linear;
            object->sampler.wrapS = Wrap::ClampToEdge;
            object->sampler.wrapT = Wrap::ClampToEdge;
        }
        defaults_[index] = object;
    }
}

std::size_t TextureStore::StorageBytes() const {
    return storage_->used.load(std::memory_order_relaxed);
}

std::shared_ptr<TextureImage> TextureStore::NewImage(std::size_t bytes, const std::uint8_t* initial) {
    if (bytes > storage_->limit - storage_->used.load(std::memory_order_relaxed)) {
        return nullptr;
    }
    auto storage = storage_;
    // The charge survives the store if an immutable draw snapshot still owns the image.
    BeforeCaptureAllocation(CaptureAllocationSite::TextureImageStorage);
    std::unique_ptr<TextureImage> image(new TextureImage);
    if (bytes != 0) {
        BeforeCaptureAllocation(CaptureAllocationSite::TextureImageStorage);
    }
    if (initial) {
        image->pixels.assign(initial, initial + bytes);
    } else {
        image->pixels.resize(bytes);
    }
    // The shared owner needs a control block; inject before charging so an injected failure is uncharged.
    BeforeCaptureAllocation(CaptureAllocationSite::TextureImageStorage);
    storage_->used.fetch_add(bytes, std::memory_order_relaxed);
    return std::shared_ptr<TextureImage>(image.release(), [storage, bytes](TextureImage* value) {
        delete value;
        storage->used.fetch_sub(bytes, std::memory_order_relaxed);
    });
}

Status TextureStore::Generate(std::size_t count, std::vector<std::uint32_t>& names) {
    if (count > namesLimit_ - objects_.size() || count > kMaximumGeneratedTextureName) {
        return Status::LimitExceeded;
    }
    std::vector<std::uint32_t> generated;
    generated.reserve(count);
    auto candidate = nextName_;
    // Search each legal name at most once. Domain exhaustion leaves both the store and output unchanged.
    for (std::uint32_t visited = 0; generated.size() < count && visited < kMaximumGeneratedTextureName; ++visited) {
        if (objects_.count(candidate) == 0) {
            generated.push_back(candidate);
        }
        candidate = candidate == kMaximumGeneratedTextureName ? 1 : candidate + 1;
    }
    if (generated.size() != count) {
        return Status::LimitExceeded;
    }
    std::size_t reserved = 0;
    try {
        for (; reserved < generated.size(); ++reserved) {
            objects_.emplace(generated[reserved], nullptr);
        }
    } catch (...) {
        // A bucket or entry allocation may fail before the whole set is reserved.
        while (reserved) {
            objects_.erase(generated[--reserved]);
        }
        throw;
    }
    nextName_ = candidate;
    names = std::move(generated);
    return Status::Ok;
}

bool TextureStore::IsTexture(std::uint32_t name) const {
    return Find(name) != nullptr;
}

std::shared_ptr<const TextureObject> TextureStore::Find(std::uint32_t name) const {
    const auto found = objects_.find(name);
    return name != 0 && found != objects_.end() ? found->second : nullptr;
}

Status TextureStore::Bind(LegacyState& state, TextureTarget target, std::uint32_t name) {
    if (!TargetValid(target)) {
        return Status::InvalidValue;
    }
    if (name != 0) {
        const auto found = objects_.find(name);
        if (found != objects_.end() && found->second && found->second->target != target) {
            return Status::InvalidOperation;
        }
        if (found == objects_.end() && objects_.size() >= namesLimit_) {
            return Status::LimitExceeded;
        }
        if (found == objects_.end() || !found->second) {
            if (generation_ == std::numeric_limits<std::uint64_t>::max()) {
                return Status::LimitExceeded;
            }
            BeforeCaptureAllocation(CaptureAllocationSite::TextureObjectVersion);
            auto object = std::make_shared<TextureObject>();
            object->target = target;
            object->generation = ++generation_;
            if (target == TextureTarget::Rectangle) {
                object->sampler.minification = Filter::Linear;
                object->sampler.wrapS = Wrap::ClampToEdge;
                object->sampler.wrapT = Wrap::ClampToEdge;
            }
            objects_[name] = object;
        }
    }
    auto& unit = state.textures[state.ActiveTexture()];
    (target == TextureTarget::Texture2D ? unit.texture2D : unit.textureRectangle) = name;
    return Status::Ok;
}

void TextureStore::Delete(LegacyState& state, const std::vector<std::uint32_t>& names) {
    for (auto name : names) {
        if (!name) {
            continue;
        }
        objects_.erase(name);
        for (auto& unit : state.textures) {
            if (unit.texture2D == name) {
                unit.texture2D = 0;
            }
            if (unit.textureRectangle == name) {
                unit.textureRectangle = 0;
            }
        }
    }
}

Status TextureStore::PixelStore(PixelStoreParameter parameter, int value) {
    if (parameter == PixelStoreParameter::UnpackRowLength) {
        if (value < 0) {
            return Status::InvalidValue;
        }
        pixelStore_.unpackRowLength = value;
    } else if (parameter == PixelStoreParameter::UnpackAlignment || parameter == PixelStoreParameter::PackAlignment) {
        if (value != 1 && value != 2 && value != 4 && value != 8) {
            return Status::InvalidValue;
        }
        (parameter == PixelStoreParameter::UnpackAlignment ? pixelStore_.unpackAlignment :
            pixelStore_.packAlignment) = value;
    } else {
        return Status::InvalidValue;
    }
    return Status::Ok;
}

std::shared_ptr<const TextureObject> TextureStore::Bound(const LegacyState& state, TextureTarget target) const {
    if (!TargetValid(target)) {
        return nullptr;
    }
    const auto name = Name(state, target);
    return name == 0 ? defaults_[static_cast<std::size_t>(target)] : objects_.at(name);
}

void TextureStore::Commit(const LegacyState& state, TextureTarget target,
    std::shared_ptr<const TextureObject> object) {
    const auto name = Name(state, target);
    if (name == 0) {
        defaults_[static_cast<std::size_t>(target)] = std::move(object);
    } else {
        objects_[name] = std::move(object);
    }
}

Status TextureStore::Parameter(const LegacyState& state, TextureTarget target, TextureParameter parameter,
    double value) {
    if (!TargetValid(target) || !std::isfinite(value) || value < 0) {
        return Status::InvalidValue;
    }
    const auto prior = Bound(state, target);
    auto sampler = prior->sampler;
    if (parameter == TextureParameter::Anisotropy) {
        if (value < 1 || value > (std::numeric_limits<float>::max)()) {
            return Status::InvalidValue;
        }
        sampler.requestedAnisotropy = static_cast<float>(value);
    } else if (value > (std::numeric_limits<int>::max)() || value != std::floor(value)) {
        return Status::InvalidValue;
    } else if (parameter == TextureParameter::MinFilter || parameter == TextureParameter::MagFilter) {
        const auto filter = static_cast<Filter>(static_cast<int>(value));
        const auto maximum = parameter == TextureParameter::MagFilter || target == TextureTarget::Rectangle ?
            Filter::Linear : Filter::LinearMipmapLinear;
        if (filter > maximum) {
            return Status::InvalidValue;
        }
        (parameter == TextureParameter::MinFilter ? sampler.minification : sampler.magnification) = filter;
    } else if (parameter == TextureParameter::WrapS || parameter == TextureParameter::WrapT) {
        const auto wrap = static_cast<Wrap>(static_cast<int>(value));
        if (wrap > Wrap::ClampToEdge || (target == TextureTarget::Rectangle && wrap == Wrap::Repeat)) {
            return Status::InvalidValue;
        }
        (parameter == TextureParameter::WrapS ? sampler.wrapS : sampler.wrapT) = wrap;
    } else if (parameter == TextureParameter::MaximumLevel) {
        sampler.maximumLevel = static_cast<int>(value);
    } else {
        return Status::InvalidValue;
    }
    const auto& current = prior->sampler;
    // Legacy drawing often repeats these calls. Keep the immutable identity so the GPU cache can reuse its image.
    if (sampler.minification == current.minification && sampler.magnification == current.magnification &&
        sampler.wrapS == current.wrapS && sampler.wrapT == current.wrapT &&
        sampler.maximumLevel == current.maximumLevel && sampler.requestedAnisotropy == current.requestedAnisotropy) {
        return Status::Ok;
    }
    BeforeCaptureAllocation(CaptureAllocationSite::TextureObjectVersion);
    auto object = std::make_shared<TextureObject>(*prior);
    object->sampler = sampler;
    Commit(state, target, std::move(object));
    return Status::Ok;
}

Status TextureStore::UploadByteExtent(const TextureUpload& upload, const PixelStoreState& unpack,
    std::size_t& output) {
    if (upload.width < 0 || upload.height < 0 || upload.width > kTextureDimension ||
        upload.height > kTextureDimension || upload.format > PixelFormat::RGB10A2) {
        return Status::InvalidValue;
    }
    std::size_t stride = 0;
    std::size_t extent = 0;
    if (!Layout(upload, unpack, stride, extent)) {
        return Status::InvalidValue;
    }
    if (extent > kTextureUploadBytes) {
        return Status::LimitExceeded;
    }
    output = extent;
    return Status::Ok;
}

Status TextureStore::ValidateUpload(const TextureUpload& upload, const PixelStoreState& unpack, bool subimage) {
    return ValidateUpload(upload, unpack, subimage, upload.bytes.size());
}

Status TextureStore::ValidateUpload(const TextureUpload& upload, const PixelStoreState& unpack, bool subimage,
    std::size_t bytes) {
    if (upload.level < 0 || upload.level >= kTextureLevels || upload.width < 0 || upload.height < 0 ||
        upload.width > kTextureDimension || upload.height > kTextureDimension || upload.x < 0 || upload.y < 0 ||
        upload.internal > InternalFormat::RGB10A2 || upload.format > PixelFormat::RGB10A2 ||
        (!subimage && (upload.x != 0 || upload.y != 0)) || (subimage && upload.allocateOnly)) {
        return Status::InvalidValue;
    }
    if (!subimage && !FormatsMatch(upload.internal, upload.format)) {
        return Status::InvalidOperation;
    }
    std::size_t stride = 0;
    std::size_t extent = 0;
    if (!Layout(upload, unpack, stride, extent)) {
        return Status::InvalidValue;
    }
    if (bytes > kTextureUploadBytes || extent > kTextureUploadBytes) {
        return Status::LimitExceeded;
    }
    return upload.allocateOnly || bytes >= extent ? Status::Ok : Status::InvalidValue;
}

Status TextureStore::Upload(const LegacyState& state, TextureTarget target, const TextureUpload& upload,
    const PixelStoreState& unpack, bool subimage) {
    return Upload(state, target, upload, unpack, subimage, upload.bytes.data(), upload.bytes.size());
}

Status TextureStore::Upload(const LegacyState& state, TextureTarget target, const TextureUpload& upload,
    const PixelStoreState& unpack, bool subimage, const std::uint8_t* pixels, std::size_t bytes) {
    const auto validation = ValidateUpload(upload, unpack, subimage, bytes);
    if (validation != Status::Ok || !TargetValid(target) || (bytes && !pixels)) {
        return validation == Status::Ok ? Status::InvalidValue : validation;
    }
    if (target == TextureTarget::Rectangle && upload.level != 0) {
        return Status::InvalidValue;
    }
    const auto prior = Bound(state, target);
    const auto found = prior->levels.find(upload.level);
    const TextureImage* old = found == prior->levels.end() ? nullptr : found->second.get();
    if (subimage && (!old || upload.x > old->width || upload.y > old->height ||
        upload.width > old->width - upload.x || upload.height > old->height - upload.y)) {
        return Status::InvalidValue;
    }
    const auto internal = subimage ? old->internal : upload.internal;
    const bool indexed = internal == InternalFormat::ColorIndex8;
    if (!FormatsMatch(internal, upload.format)) {
        return Status::InvalidOperation;
    }
    if (subimage && (upload.width == 0 || upload.height == 0)) {
        return Status::Ok;
    }
    const auto width = subimage ? old->width : upload.width;
    const auto height = subimage ? old->height : upload.height;
    std::size_t size = 0;
    if (!MultiplySize(static_cast<std::size_t>(width), static_cast<std::size_t>(height), size) ||
        !MultiplySize(size, indexed ? 1 : 4, size)) {
        return Status::LimitExceeded;
    }
    std::size_t stride = 0;
    std::size_t extent = 0;
    Layout(upload, unpack, stride, extent);
    const auto components = Components(upload.format);
    const auto rowBytes = static_cast<std::size_t>(upload.width) * components;
    const bool copyRows = indexed || internal == InternalFormat::RGB10A2 || (upload.format == PixelFormat::RGBA &&
        (internal == InternalFormat::RGBA || internal == InternalFormat::RGBA8));
    const auto offset = (static_cast<std::size_t>(upload.y) * width + upload.x) * components;
    const auto destinationStride = static_cast<std::size_t>(width) * components;
    if (subimage && old->defined && copyRows) {
        // Pixel-store padding is outside the uploaded rectangle.
        bool unchanged = true;
        for (int y = 0; y < upload.height && unchanged; ++y) {
            unchanged = std::memcmp(pixels + static_cast<std::size_t>(y) * stride,
                old->pixels.data() + offset + static_cast<std::size_t>(y) * destinationStride, rowBytes) == 0;
        }
        if (unchanged) {
            return Status::Ok;
        }
    }
    const bool directCopy = !upload.allocateOnly && copyRows && size != 0 &&
        upload.width == width && upload.height == height && stride == rowBytes;
    const auto* initial = directCopy ? pixels : subimage ? old->pixels.data() : nullptr;
    auto image = NewImage(size, initial);
    if (!image) {
        return Status::LimitExceeded;
    }
    image->width = width;
    image->height = height;
    image->internal = internal;
    // Subimage texels can be sampled immediately, even when the original allocation had no source pixels.
    image->defined = !upload.allocateOnly;
    if (!directCopy && !upload.allocateOnly && upload.width && upload.height) {
        if (copyRows) {
            // Skip source row padding and preserve pixels outside the subimage.
            for (int y = 0; y < upload.height; ++y) {
                const auto source = pixels + static_cast<std::size_t>(y) * stride;
                const auto destination = offset + static_cast<std::size_t>(y) * destinationStride;
                std::copy_n(source, rowBytes, image->pixels.data() + destination);
            }
        } else if (upload.format == PixelFormat::BGRA && StoresComponentsUnchanged(internal)) {
            // Browser and video frames arrive as BGRA. Swap each row without per-texel format dispatch.
            for (int y = 0; y < upload.height; ++y) {
                SwapRedBlue(pixels + static_cast<std::size_t>(y) * stride,
                    image->pixels.data() + offset + static_cast<std::size_t>(y) * destinationStride, upload.width);
            }
        } else {
            for (int y = 0; y < upload.height; ++y) {
                for (int x = 0; x < upload.width; ++x) {
                    const auto* pixel = pixels + static_cast<std::size_t>(y) * stride +
                        static_cast<std::size_t>(x) * components;
                    const auto destination = static_cast<std::size_t>(y + upload.y) * static_cast<std::size_t>(width) +
                        static_cast<std::size_t>(x + upload.x);
                    auto value = Decode(pixel, upload.format);
                    StoreComponents(value, internal);
                    std::copy(value.begin(), value.end(), image->pixels.begin() + destination * value.size());
                }
            }
        }
    }
    BeforeCaptureAllocation(CaptureAllocationSite::TextureObjectVersion);
    auto object = std::make_shared<TextureObject>(*prior);
    object->levels[upload.level] = std::move(image);
    ++object->revision;
    auto& update = object->recentUpdates[object->revision % kTrackedTextureUpdates];
    update.revision = object->revision;
    update.level = upload.level;
    update.x = subimage ? upload.x : 0;
    update.y = subimage ? upload.y : 0;
    update.width = subimage ? upload.width : width;
    update.height = subimage ? upload.height : height;
    Commit(state, target, std::move(object));
    return Status::Ok;
}

Status TextureStore::Palette(const std::vector<std::uint8_t>& bytes) {
    if (bytes.size() != kPaletteBytes) {
        return Status::InvalidValue;
    }
    SharedPalette value{};
    std::copy(bytes.begin(), bytes.end(), value.begin());
    const auto found = paletteVersions_.find(value);
    if (found != paletteVersions_.end()) {
        found->second.lastUse = ++paletteUseSerial_;
        palette_ = found->second.palette;
        return Status::Ok;
    }
    auto palette = palette_ && *palette_ == value ? palette_ : std::make_shared<SharedPalette>(value);
    // GoldSrc has 350 palette slots. Keep those identities across frames without retaining
    // unbounded palettes supplied by callers that change their colors continuously.
    constexpr std::size_t kCachedPaletteEntries = 512;
    if (paletteVersions_.size() == kCachedPaletteEntries) {
        auto oldest = paletteVersions_.begin();
        auto entry = oldest;
        for (++entry; entry != paletteVersions_.end(); ++entry) {
            if (entry->second.lastUse < oldest->second.lastUse) {
                oldest = entry;
            }
        }
        paletteVersions_.erase(oldest);
    }
    paletteVersions_.emplace(std::move(value), PaletteVersion{palette, ++paletteUseSerial_});
    palette_ = std::move(palette);
    return Status::Ok;
}

const std::shared_ptr<const TextureObject>& TextureStore::CaptureBinding(const TextureUnitState& binding,
    TextureTarget target, TextureCapture capture) const {
    const bool rectangle = target == TextureTarget::Rectangle;
    if (capture == TextureCapture::SampledBindings) {
        // Enabled rectangle texturing takes precedence over 2D on this unit.
        const bool enabled = rectangle ? binding.enabledRectangle : !binding.enabledRectangle && binding.enabled2D;
        if (!enabled) {
            static const std::shared_ptr<const TextureObject> absent;
            return absent;
        }
    }
    const auto name = rectangle ? binding.textureRectangle : binding.texture2D;
    return name ? objects_.at(name) : defaults_[static_cast<std::size_t>(target)];
}

std::array<TextureResources, kTextureUnits> TextureStore::Capture(const LegacyState& state,
    TextureCapture capture) const {
    std::array<TextureResources, kTextureUnits> resources;
    for (std::size_t unit = 0; unit < resources.size(); ++unit) {
        const auto& binding = state.textures[unit];
        resources[unit].texture2D = CaptureBinding(binding, TextureTarget::Texture2D, capture);
        resources[unit].rectangle = CaptureBinding(binding, TextureTarget::Rectangle, capture);
    }
    return resources;
}

bool TextureStore::MatchesCapture(const LegacyState& state, TextureCapture capture,
    const std::array<TextureResources, kTextureUnits>& resources) const {
    for (std::size_t unit = 0; unit < resources.size(); ++unit) {
        const auto& binding = state.textures[unit];
        if (resources[unit].texture2D != CaptureBinding(binding, TextureTarget::Texture2D, capture) ||
            resources[unit].rectangle != CaptureBinding(binding, TextureTarget::Rectangle, capture)) {
            return false;
        }
    }
    return true;
}

EngineTextureCache::EngineTextureCache() {
    names_.fill(-1);
}

Status EngineTextureCache::Select(std::size_t unit) {
    if (unit >= names_.size()) {
        return Status::InvalidValue;
    }
    unit_ = unit;
    return Status::Ok;
}

EngineBindDecision EngineTextureCache::Bind(std::uint32_t encodedHandle) {
    constexpr std::uint32_t NameMask = 0xffff;
    constexpr std::uint32_t SignBitHighWord = 0x8000;
    const auto name = encodedHandle & NameMask;
    if (names_[unit_] == static_cast<int>(name)) {
        return {false, name, -1};
    }
    names_[unit_] = static_cast<int>(name);
    const auto high = encodedHandle >> 16;
    const int palette = high != 0 && high < SignBitHighWord ? static_cast<int>(high) - 1 : -1;
    return {true, name, palette};
}

}
}
