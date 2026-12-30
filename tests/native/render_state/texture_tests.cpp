#include "legacy_commands.h"
#include "legacy_texture.h"
#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace cse::render;

namespace {
void Check(bool value, const char* message) {
    if (!value) {
        std::fprintf(stderr, "FAIL texture capture: %s\n", message);
        std::exit(EXIT_FAILURE);
    }
}

Command Bind(std::uint32_t name, TextureTarget target = TextureTarget::Texture2D) {
    Command command;
    command.op = Op::BindTexture;
    command.argument = static_cast<std::uint32_t>(target);
    command.second = name;
    return command;
}

void Send(Recorder& recorder, const Command& command) {
    Check(recorder.Submit(command) == Status::Ok, "valid command");
}

void Triangle(Recorder& recorder) {
    Command command;
    command.op = Op::Begin;
    Send(recorder, command);
    command.op = Op::Vertex;
    Send(recorder, command);
    command.values[0] = 1;
    Send(recorder, command);
    command.values[1] = 1;
    Send(recorder, command);
    command.op = Op::End;
    Send(recorder, command);
}

Command Image() {
    Command command;
    command.op = Op::TextureImage;
    command.upload.width = 2;
    command.upload.height = 1;
    command.upload.bytes = {255, 0, 0, 255, 0, 255, 0, 255};
    return command;
}

void Names() {
    Recorder recorder;
    std::vector<std::uint32_t> names;
    Check(recorder.GenerateTextures(2, names) == Status::Ok && names.size() == 2, "reserve names");
    Check(names[0] != 0 && names[1] != 0 && names[0] != names[1], "unique nonzero names");
    Check(!recorder.Textures().IsTexture(names[0]), "reserved name is not yet a texture");
    Send(recorder, Bind(names[0]));
    Check(recorder.Textures().IsTexture(names[0]), "binding realizes texture");
    Check(recorder.Submit(Bind(names[0], TextureTarget::Rectangle)) == Status::InvalidOperation,
        "realized target is immutable");
    Send(recorder, Image());
    Triangle(recorder);
    const auto old = recorder.Draws()[0].resources[0].texture2D;
    Command remove;
    remove.op = Op::DeleteTextures;
    remove.names = {0, names[0], names[0], 123456};
    Send(recorder, remove);
    Check(!recorder.Textures().IsTexture(names[0]) && recorder.State().textures[0].texture2D == 0,
        "delete ignores absent names and unbinds");
    Send(recorder, Bind(names[0]));
    Triangle(recorder);
    Check(old->generation != recorder.Draws()[1].resources[0].texture2D->generation,
        "reused name has new identity");
    Check(old->levels.at(0)->pixels == std::vector<std::uint8_t>({255, 0, 0, 255, 0, 255, 0, 255}),
        "deleted snapshot owns old image");
    Send(recorder, Bind(0xf1234567));
    Check(recorder.State().textures[0].texture2D == 0xf1234567, "raw GL name keeps all 32 bits");
}

void CaptureUnits() {
    LegacyState state;
    TextureStore store;
    const auto default2D = store.Bound(state, TextureTarget::Texture2D);
    const auto defaultRectangle = store.Bound(state, TextureTarget::Rectangle);
    constexpr std::array<std::uint32_t, kTextureUnits> kNames2D{{11, 22, 33}};
    constexpr std::array<std::uint32_t, kTextureUnits> kNamesRectangle{{44, 55, 66}};
    for (std::size_t unit = 0; unit < kTextureUnits; ++unit) {
        Check(state.SelectTexture(static_cast<std::uint32_t>(unit)) == Status::Ok, "select capture unit");
        Check(store.Bind(state, TextureTarget::Texture2D, kNames2D[unit]) == Status::Ok, "bind unit 2D");
        Check(store.Bind(state, TextureTarget::Rectangle, kNamesRectangle[unit]) == Status::Ok,
            "bind unit rectangle");
    }
    Check(state.SelectMatrix(MatrixMode::Texture) == Status::Ok, "select independent texture stack");
    Check(state.Push() == Status::Ok, "push selected texture matrix");
    state.Translate(2, 3, 4);
    const auto captured = store.Capture(state);
    for (std::size_t unit = 0; unit < kTextureUnits; ++unit) {
        Check(captured[unit].texture2D == store.Find(kNames2D[unit]), "capture each unit's 2D object");
        Check(captured[unit].rectangle == store.Find(kNamesRectangle[unit]), "capture each unit's rectangle");
    }
    Check(state.ActiveTexture() == 2 && state.Mode() == MatrixMode::Texture &&
        state.Depth(MatrixMode::Texture, 2) == 2 && state.Matrix(MatrixMode::Texture, 2).values[12] == 2 &&
        state.Matrix(MatrixMode::Texture, 0).values[12] == 0, "capture preserves selection and matrix stacks");

    Check(state.SelectTexture(1) == Status::Ok, "select unit for default binding");
    Check(store.Bind(state, TextureTarget::Texture2D, 0) == Status::Ok, "bind shared default 2D");
    Check(store.Bind(state, TextureTarget::Rectangle, 0) == Status::Ok, "bind shared default rectangle");
    const auto defaults = store.Capture(state);
    Check(defaults[1].texture2D == default2D && defaults[1].rectangle == defaultRectangle &&
        defaults[1].texture2D != defaults[1].rectangle, "zero names retain distinct target defaults");
    Check(defaults[0].texture2D == captured[0].texture2D && defaults[2].rectangle == captured[2].rectangle,
        "default binding cannot affect another unit");

    Check(state.SelectTexture(2) == Status::Ok, "select sampler mutation unit");
    Check(store.Parameter(state, TextureTarget::Rectangle, TextureParameter::MagFilter,
        static_cast<double>(Filter::Nearest)) == Status::Ok, "change rectangle sampler version");
    const auto changed = store.Capture(state);
    Check(changed[2].rectangle != captured[2].rectangle &&
        captured[2].rectangle->sampler.magnification == Filter::Linear &&
        changed[2].rectangle->sampler.magnification == Filter::Nearest, "capture retains immutable old version");
    store.Delete(state, {kNames2D[0], kNamesRectangle[2]});
    const auto deleted = store.Capture(state);
    Check(deleted[0].texture2D == default2D && deleted[2].rectangle == defaultRectangle,
        "deleted bindings resolve to target defaults");
    Check(captured[0].texture2D && captured[2].rectangle, "captured objects survive deletion");
    Check(store.Bind(state, TextureTarget::Rectangle, kNamesRectangle[2]) == Status::Ok, "reuse deleted name");
    Check(store.Capture(state)[2].rectangle->generation != captured[2].rectangle->generation,
        "reused name captures the new generation");
}

void Uploads() {
    Recorder recorder;
    Send(recorder, Bind(7));
    Command command = Image();
    command.upload.width = 1;
    command.upload.height = 2;
    command.upload.format = PixelFormat::RGB;
    command.upload.bytes = {1, 2, 3, 99, 4, 5, 6};
    Send(recorder, command);
    command.upload.bytes.assign(7, 77);
    Triangle(recorder);
    Check(recorder.Draws()[0].resources[0].texture2D->levels.at(0)->pixels ==
        std::vector<std::uint8_t>({1, 2, 3, 255, 4, 5, 6, 255}), "default alignment4 excludes padding");
    Command pixel;
    pixel.op = Op::PixelStore;
    pixel.argument = static_cast<std::uint32_t>(PixelStoreParameter::UnpackRowLength);
    pixel.values[0] = 3;
    Send(recorder, pixel);
    command.upload.format = PixelFormat::BGRA;
    command.upload.bytes = {3, 2, 1, 4, 90, 90, 90, 90, 91, 91, 91, 91, 7, 6, 5, 8};
    Send(recorder, command);
    Triangle(recorder);
    Check(recorder.Draws()[1].resources[0].texture2D->levels.at(0)->pixels ==
        std::vector<std::uint8_t>({1, 2, 3, 4, 5, 6, 7, 8}), "BGRA row-length stride");
    command.op = Op::TextureSubImage;
    command.upload.height = 1;
    command.upload.y = 1;
    command.upload.format = PixelFormat::RGBA;
    command.upload.bytes = {9, 10, 11, 12};
    Send(recorder, command);
    Triangle(recorder);
    Check(recorder.Draws()[2].resources[0].texture2D->levels.at(0)->pixels ==
        std::vector<std::uint8_t>({1, 2, 3, 4, 9, 10, 11, 12}), "subimage selected rectangle");
    command.upload.x = 1;
    Check(recorder.Submit(command) == Status::InvalidValue, "subimage bounds checked");
    Check(recorder.Draws()[1].resources[0].texture2D->levels.at(0)->pixels[4] == 5,
        "later subimage cannot change prior draw");
    Recorder copy = recorder;
    copy.ClearDraws();
    command.upload.x = 0;
    command.upload.bytes[0] = 13;
    Send(copy, command);
    Check(recorder.Textures().Bound(recorder.State(), TextureTarget::Texture2D)->levels.at(0)->pixels[4] == 9,
        "copied context mutations independent");
}

void PaddedSubimage() {
    LegacyState state;
    TextureStore store;
    TextureUpload image;
    image.width = 4;
    image.height = 3;
    image.format = PixelFormat::RGBA;
    image.internal = InternalFormat::RGBA8;
    image.bytes.resize(48);
    for (std::size_t index = 0; index < image.bytes.size(); ++index) {
        image.bytes[index] = static_cast<std::uint8_t>(index);
    }
    Check(store.Upload(state, TextureTarget::Texture2D, image, {}, false) == Status::Ok, "base image");
    const auto original = store.Bound(state, TextureTarget::Texture2D);
    TextureUpload update = image;
    update.width = 2;
    update.height = 2;
    update.x = 1;
    update.y = 1;
    update.bytes = {101, 102, 103, 104, 105, 106, 107, 108, 250, 250, 250, 250, 251, 251, 251, 251,
        111, 112, 113, 114, 115, 116, 117, 118};
    PixelStoreState packing;
    packing.unpackRowLength = 3;
    packing.unpackAlignment = 8;
    Check(store.Upload(state, TextureTarget::Texture2D, update, packing, true) == Status::Ok,
        "non-origin subimage with padded source rows");
    auto expected = image.bytes;
    for (std::size_t index = 0; index < 8; ++index) {
        expected[20 + index] = update.bytes[index];
        expected[36 + index] = update.bytes[16 + index];
    }
    Check(store.Bound(state, TextureTarget::Texture2D)->levels.at(0)->pixels == expected,
        "subimage copies only visible row bytes");
    Check(original->levels.at(0)->pixels == image.bytes, "subimage preserves queued version");

    const auto updated = store.Bound(state, TextureTarget::Texture2D);
    const auto charged = store.StorageBytes();
    update.bytes[8] ^= 255;
    update.bytes[15] ^= 255;
    Check(store.Upload(state, TextureTarget::Texture2D, update, packing, true) == Status::Ok,
        "same logical subimage with changed source padding");
    Check(store.Bound(state, TextureTarget::Texture2D) == updated && store.StorageBytes() == charged,
        "unchanged canonical rows retain the same version and storage");
    update.bytes[16] ^= 255;
    Check(store.Upload(state, TextureTarget::Texture2D, update, packing, true) == Status::Ok,
        "change a visible byte in the second row");
    Check(store.Bound(state, TextureTarget::Texture2D) != updated &&
        store.Bound(state, TextureTarget::Texture2D)->levels.at(0)->pixels[36] == update.bytes[16] &&
        updated->levels.at(0)->pixels == expected, "changed row creates an exact immutable version");
}

// Texels of 10 bits a color, as the pages of smooth light have, stay bit for bit what the caller gave.
void PackedTexels() {
    constexpr int kWidth = 4;
    constexpr int kHeight = 3;
    constexpr std::size_t kTexelBytes = 4;
    LegacyState state;
    TextureStore store;
    const auto current = [&] {
        return store.Bound(state, TextureTarget::Texture2D);
    };
    TextureUpload page;
    page.width = kWidth;
    page.height = kHeight;
    page.internal = InternalFormat::RGB10A2;
    page.format = PixelFormat::RGB10A2;
    for (std::size_t index = 0; index < kWidth * kHeight * kTexelBytes; ++index) {
        page.bytes.push_back(static_cast<std::uint8_t>(index * 37 + 11));
    }
    Check(store.Upload(state, TextureTarget::Texture2D, page, {}, false) == Status::Ok, "packed page");
    const auto first = current();
    Check(first->levels.at(0)->pixels == page.bytes && first->levels.at(0)->internal == InternalFormat::RGB10A2 &&
        store.StorageBytes() == page.bytes.size(), "packed page keeps its bits");

    // Two texels in the last two rows, taken out of rows as long as the page.
    TextureUpload part = page;
    part.x = 1;
    part.y = 1;
    part.width = 2;
    part.height = 2;
    part.bytes.assign((kWidth + 2) * kTexelBytes, 0xa5);
    PixelStoreState rows;
    rows.unpackRowLength = kWidth;
    std::size_t extent = 0;
    Check(TextureStore::UploadByteExtent(part, rows, extent) == Status::Ok && extent == part.bytes.size(),
        "packed texels have four bytes");
    Check(store.Upload(state, TextureTarget::Texture2D, part, rows, true) == Status::Ok, "part of a packed page");
    auto expected = page.bytes;
    for (const std::size_t texel : {5, 6, 9, 10}) {
        std::fill_n(expected.begin() + static_cast<std::ptrdiff_t>(texel * kTexelBytes), kTexelBytes,
            static_cast<unsigned char>(0xa5));
    }
    const auto second = current();
    Check(second->levels.at(0)->pixels == expected && second->levels.at(0)->internal == InternalFormat::RGB10A2,
        "only the part changes");
    Check(first->levels.at(0)->pixels == page.bytes, "a queued draw keeps the old page");
    const auto& update = second->recentUpdates[second->revision % kTrackedTextureUpdates];
    Check(second->revision == first->revision + 1 && update.x == 1 && update.y == 1 && update.width == 2 &&
        update.height == 2, "the part is known to the GPU cache");
    Check(store.Upload(state, TextureTarget::Texture2D, part, rows, true) == Status::Ok && current() == second,
        "the same texels again keep the version");

    // The other formats would read the bits in another way.
    auto wrong = page;
    wrong.format = PixelFormat::RGBA;
    Check(store.Upload(state, TextureTarget::Texture2D, wrong, {}, false) == Status::InvalidOperation,
        "bytes cannot make a packed page");
    Check(store.Upload(state, TextureTarget::Texture2D, wrong, {}, true) == Status::InvalidOperation,
        "bytes cannot change a packed page");
    wrong = page;
    wrong.internal = InternalFormat::RGBA8;
    Check(store.Upload(state, TextureTarget::Texture2D, wrong, {}, false) == Status::InvalidOperation,
        "packed texels cannot make a page of bytes");
    Check(current() == second, "refused uploads change nothing");
    wrong.format = PixelFormat::RGBA;
    Check(store.Upload(state, TextureTarget::Texture2D, wrong, {}, false) == Status::Ok, "page of bytes");
    Check(store.Upload(state, TextureTarget::Texture2D, page, {}, true) == Status::InvalidOperation,
        "packed texels cannot change a page of bytes");
}

void Palettes() {
    Recorder recorder;
    Send(recorder, Bind(3));
    Command image = Image();
    image.upload.internal = InternalFormat::ColorIndex8;
    image.upload.format = PixelFormat::ColorIndex;
    image.upload.bytes = {0, 1};
    Send(recorder, image);
    Command palette;
    palette.op = Op::SharedPalette;
    palette.upload.bytes.assign(kPaletteBytes, 0);
    palette.upload.bytes[0] = 255;
    palette.upload.bytes[4] = 255;
    Send(recorder, palette);
    Triangle(recorder);
    palette.upload.bytes[0] = 13;
    Send(recorder, palette);
    Triangle(recorder);
    palette.upload.bytes[0] = 255;
    Send(recorder, palette);
    Triangle(recorder);
    Check((*recorder.Draws()[0].palette)[0] == 255 && (*recorder.Draws()[1].palette)[0] == 13,
        "shared palette changes preserve past draw");
    Check(recorder.Draws()[0].palette == recorder.Draws()[2].palette,
        "switching back to an unchanged shared palette reuses its identity");
    TextureStore paletteStore;
    Check(paletteStore.Palette(palette.upload.bytes) == Status::Ok, "store first palette");
    std::weak_ptr<const SharedPalette> firstPalette = paletteStore.PaletteSnapshot();
    palette.upload.bytes[0] = 13;
    Check(paletteStore.Palette(palette.upload.bytes) == Status::Ok, "switch palette without retained draw");
    Check(!firstPalette.expired(), "palette cache keeps identities across completed frames");
    palette.upload.bytes[0] = 255;
    Check(paletteStore.Palette(palette.upload.bytes) == Status::Ok &&
        paletteStore.PaletteSnapshot() == firstPalette.lock(), "completed frames reuse prior palette identity");
    EngineTextureCache cache;
    auto decision = cache.Bind(0x00020007);
    Check(decision.bind && decision.name == 7 && decision.paletteIndex == 1, "upper16 palette encoding");
    decision = cache.Bind(0x00030007);
    Check(!decision.bind && decision.paletteIndex == -1, "same low16 skips palette change as source");
    Check(cache.Select(1) == Status::Ok, "engine cache unit select");
    Check(cache.Bind(0x00030007).paletteIndex == 2, "per-unit cached names");
    Check(cache.Bind(0x80000008).paletteIndex == -1, "negative encoded handle has no palette selection");
}

void ListsAndBounds() {
    CaptureLimits limits;
    limits.textureStorageBytes = 16;
    Recorder recorder(limits);
    Send(recorder, Bind(4));
    Check(recorder.BeginList(1, false) == Status::Ok, "compile upload list");
    Send(recorder, Image());
    Triangle(recorder);
    Check(recorder.EndList() == Status::Ok, "owned upload list");
    Command pixel;
    pixel.op = Op::PixelStore;
    pixel.argument = static_cast<std::uint32_t>(PixelStoreParameter::UnpackRowLength);
    pixel.values[0] = 100;
    Send(recorder, pixel);
    Command call;
    call.op = Op::CallList;
    call.argument = 1;
    Send(recorder, call);
    Check(recorder.Draws()[0].resources[0].texture2D->levels.at(0)->pixels.size() == 8,
        "list upload retains capture-time unpack state and bytes");
    Send(recorder, Image());
    Check(recorder.Submit(Image()) == Status::LimitExceeded, "retained images consume bounded storage");
    recorder.ClearDraws();
    Check(recorder.Submit(Image()) == Status::Ok, "released snapshot restores storage budget");
    pixel.values[0] = -1;
    Check(recorder.Submit(pixel) == Status::InvalidValue, "negative row length rejected");
}

void Formats() {
    Recorder recorder;
    Send(recorder, Bind(8));
    Command pixel;
    pixel.op = Op::PixelStore;
    pixel.values[0] = 1;
    Send(recorder, pixel);
    auto image = Image();
    image.upload.width = 1;
    image.upload.format = PixelFormat::Alpha;
    image.upload.internal = InternalFormat::Alpha8;
    image.upload.bytes = {17};
    Send(recorder, image);
    auto texture = [&recorder]() {
        return recorder.Textures().Bound(recorder.State(), TextureTarget::Texture2D)->levels.at(0);
    };
    Check(texture()->pixels == std::vector<std::uint8_t>({255, 255, 255, 17}), "alpha sampling components");
    image.upload.format = PixelFormat::Luminance;
    image.upload.internal = InternalFormat::Intensity8;
    Send(recorder, image);
    Check(texture()->pixels == std::vector<std::uint8_t>({17, 17, 17, 17}), "intensity sampling components");
    image.upload.internal = InternalFormat::Luminance8;
    Send(recorder, image);
    Check(texture()->pixels == std::vector<std::uint8_t>({17, 17, 17, 255}), "luminance sampling components");
    image.upload.internal = InternalFormat::RGBA8;
    image.upload.format = PixelFormat::LuminanceAlpha;
    image.upload.bytes = {17, 34};
    Send(recorder, image);
    Check(texture()->pixels == std::vector<std::uint8_t>({17, 17, 17, 34}), "luminance-alpha source");
    image.upload.format = PixelFormat::RGBA;
    image.upload.internal = InternalFormat::RGB;
    image.upload.bytes = {17, 34, 51, 68};
    Send(recorder, image);
    Check(texture()->internal == InternalFormat::RGB && texture()->pixels[3] == 255,
        "unsized request remains distinct; backend storage precision is not invented");
    image.upload.internal = InternalFormat::RGB5A1;
    image.upload.bytes = {17, 34, 51, 68};
    Send(recorder, image);
    Check(texture()->internal == InternalFormat::RGB5A1 && texture()->pixels[3] == 68,
        "requested low precision retained without inventing CPU quantization");
    image.upload.internal = InternalFormat::RGBA8;
    image.upload.allocateOnly = true;
    image.upload.bytes.clear();
    Send(recorder, image);
    Check(!texture()->defined, "null allocation never promises initialized pixels");
    image.op = Op::TextureSubImage;
    image.upload.allocateOnly = false;
    image.upload.bytes = {1, 2, 3, 4};
    Send(recorder, image);
    Check(texture()->defined && texture()->pixels[0] == 1, "full update defines null-allocated image");
    image.op = Op::TextureImage;
    image.upload.level = 1;
    Send(recorder, image);
    Check(recorder.Textures().Bound(recorder.State(), TextureTarget::Texture2D)->levels.size() == 2,
        "independent explicit mip images");
    Send(recorder, Bind(9, TextureTarget::Rectangle));
    image.argument = static_cast<std::uint32_t>(TextureTarget::Rectangle);
    Check(recorder.Submit(image) == Status::InvalidValue, "rectangle rejects nonzero mip level");
    image.upload.level = 0;
    Send(recorder, image);
    Check(recorder.Textures().Bound(recorder.State(), TextureTarget::Rectangle)->levels.at(0)->pixels[0] == 1,
        "rectangle image separate from 2D binding");
}

void RasterAndSampler() {
    Recorder recorder;
    Send(recorder, Bind(7));
    Command command;
    command.op = Op::TextureParameter;
    command.second = static_cast<std::uint32_t>(TextureParameter::MinFilter);
    command.values[0] = static_cast<double>(Filter::LinearMipmapLinear);
    Send(recorder, command);
    command.second = static_cast<std::uint32_t>(TextureParameter::MagFilter);
    Check(recorder.Submit(command) == Status::InvalidValue, "magnification rejects mip filter");
    command.second = static_cast<std::uint32_t>(TextureParameter::Anisotropy);
    command.values[0] = 4;
    Send(recorder, command);
    Triangle(recorder);
    command.values[0] = 8;
    Send(recorder, command);
    Check(recorder.Draws()[0].resources[0].texture2D->sampler.requestedAnisotropy == 4,
        "sampler mutation preserves prior draw; hardware clamp remains backend policy");
    command.op = Op::ActiveTexture;
    command.argument = 2;
    Send(recorder, command);
    command.op = Op::TextureEnvironment;
    command.argument = static_cast<std::uint32_t>(EnvironmentParameter::Mode);
    command.second = static_cast<std::uint32_t>(EnvironmentMode::Combine);
    Send(recorder, command);
    command.argument = static_cast<std::uint32_t>(EnvironmentParameter::RGBScale);
    command.second = 2;
    Send(recorder, command);
    Check(recorder.State().textures[2].rgbScale == 2 && recorder.State().textures[0].rgbScale == 1,
        "detail environment is per unit");
    command.op = Op::FogMode;
    command.argument = static_cast<std::uint32_t>(FogMode::ExponentialSquared);
    Send(recorder, command);
    command.op = Op::FogDensity;
    command.values[0] = 0.25;
    Send(recorder, command);
    command.values[0] = -1;
    Check(recorder.Submit(command) == Status::InvalidValue && recorder.State().raster.fogDensity == 0.25f,
        "negative fog density leaves state unchanged");
    command.op = Op::PolygonMode;
    command.argument = static_cast<std::uint32_t>(Cull::Front);
    command.second = static_cast<std::uint32_t>(PolygonMode::Line);
    Send(recorder, command);
    command.op = Op::PolygonOffset;
    command.values[0] = -1;
    command.values[1] = -2;
    Send(recorder, command);
    command.op = Op::Enable;
    command.argument = static_cast<std::uint32_t>(Capability::PolygonOffsetFill);
    command.values[0] = 1;
    Send(recorder, command);
    Triangle(recorder);
    const auto& raster = recorder.Draws().back().raster;
    Check(raster.fogMode == FogMode::ExponentialSquared && raster.fogDensity == 0.25f,
        "fog captured with draw");
    Check(raster.polygonMode[0] == PolygonMode::Line && raster.polygonMode[1] == PolygonMode::Fill &&
        raster.enabled.back() && raster.polygonOffset == std::array<float, 2>{{-1, -2}}, "polygon state capture");
    command.op = Op::WaterWarp;
    command.argument = 1;
    command.values[0] = 0.5;
    Send(recorder, command);
    Triangle(recorder);
    Check(recorder.Draws().back().raster.waterWarp && recorder.Draws().back().raster.waterPhase == 0.5f,
        "water ripple captured with draw");
    command.argument = 0;
    command.values[0] = 0;
    Send(recorder, command);
    Triangle(recorder);
    Check(!recorder.Draws().back().raster.waterWarp, "water ripple ends with its surface");
    Check(recorder.Draws().back().raster.fogGrid == FogGrid::None, "draws use no fog grid unless they say so");
    command.op = Op::FogGrid;
    for (const auto mode : {FogGrid::Surface, FogGrid::Sky, FogGrid::None}) {
        command.argument = static_cast<std::uint32_t>(mode);
        Send(recorder, command);
        Triangle(recorder);
        Check(recorder.Draws().back().raster.fogGrid == mode, "fog grid captured with draw");
    }
    Check(recorder.Draws().back().raster.smoothColor == SmoothColor::Off, "draws have plain colors unless they say so");
    command.op = Op::SmoothColor;
    for (const auto mode : {SmoothColor::Noise, SmoothColor::NoiseAndLight, SmoothColor::Off}) {
        command.argument = static_cast<std::uint32_t>(mode);
        Send(recorder, command);
        Triangle(recorder);
        Check(recorder.Draws().back().raster.smoothColor == mode, "smooth color captured with draw");
    }
}

void Lifetime() {
    constexpr int kLifetimeCycles = 128;
    DrawPacket retained;
    for (int cycle = 0; cycle < kLifetimeCycles; ++cycle) {
        Recorder recorder;
        Send(recorder, Bind(17));
        Send(recorder, Image());
        Triangle(recorder);
        retained = recorder.Draws()[0];
        Command remove;
        remove.op = Op::DeleteTextures;
        remove.names = {17};
        Send(recorder, remove);
        recorder.ClearDraws();
        Check(recorder.Textures().StorageBytes() == 8, "detached draw remains storage owner");
    }
    Check(retained.resources[0].texture2D->levels.at(0)->pixels[0] == 255,
        "snapshot survives recorder and native-name lifetime");
    Recorder recorder;
    Send(recorder, Bind(17));
    Send(recorder, Image());
    Command remove;
    remove.op = Op::DeleteTextures;
    remove.names = {17};
    Send(recorder, remove);
    Check(recorder.Textures().StorageBytes() == 0, "unretained deleted storage released");
}

// Frees the snapshots it receives on a thread of its own, as the render thread does with frames.
class SnapshotReleaser {
public:
    using Snapshots = std::vector<std::shared_ptr<const TextureObject>>;

    SnapshotReleaser() : thread_([this]() {
        Loop();
    }) {}

    ~SnapshotReleaser() {
        Finish();
    }

    SnapshotReleaser(const SnapshotReleaser&) = delete;
    SnapshotReleaser& operator=(const SnapshotReleaser&) = delete;

    void Release(Snapshots& snapshots) {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            for (auto& snapshot : snapshots) {
                pending_.push_back(std::move(snapshot));
            }
        }
        snapshots.clear();
        changed_.notify_one();
    }

    // Returns after the last snapshot is freed.
    void Finish() {
        if (!thread_.joinable()) {
            return;
        }
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            finished_ = true;
        }
        changed_.notify_one();
        thread_.join();
    }

private:
    void Loop() {
        for (;;) {
            Snapshots released;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                changed_.wait(lock, [this]() {
                    return finished_ || !pending_.empty();
                });
                if (pending_.empty()) {
                    return;
                }
                released.swap(pending_);
            }
        }
    }

    std::mutex mutex_;
    std::condition_variable changed_;
    Snapshots pending_;
    bool finished_ = false;
    // Last, because the thread uses the members above.
    std::thread thread_;
};

void ReleaseOnAnotherThread() {
    constexpr std::uint32_t kTextures = 4;
    constexpr int kUploads = 100000;
    constexpr std::size_t kSnapshotsPerFrame = 64;
    constexpr std::size_t kImageBytes = 8;
    Recorder recorder;
    SnapshotReleaser releaser;
    SnapshotReleaser::Snapshots snapshots;
    for (int upload = 0; upload < kUploads; ++upload) {
        const std::uint32_t name = 1 + static_cast<std::uint32_t>(upload) % kTextures;
        Send(recorder, Bind(name));
        Send(recorder, Image());
        snapshots.push_back(recorder.Textures().Find(name));
        if (snapshots.size() == kSnapshotsPerFrame) {
            releaser.Release(snapshots);
        }
    }
    releaser.Release(snapshots);
    releaser.Finish();
    Check(recorder.Textures().StorageBytes() == kTextures * kImageBytes,
        "storage released on another thread is counted exactly");
}
}

int main(int argc, char** argv) {
    Check(argc == 2, "case required");
    const std::string test = argv[1];
    if (test == "names") {
        Names();
    } else if (test == "capture-units") {
        CaptureUnits();
    } else if (test == "uploads") {
        Uploads();
        PaddedSubimage();
    } else if (test == "palettes") {
        Palettes();
    } else if (test == "lists-bounds") {
        ListsAndBounds();
    } else if (test == "formats") {
        Formats();
    } else if (test == "packed") {
        PackedTexels();
    } else if (test == "raster") {
        RasterAndSampler();
    } else if (test == "lifetime") {
        Lifetime();
    } else if (test == "threads") {
        ReleaseOnAnotherThread();
    } else {
        Check(false, "unknown case");
    }
    std::printf("PASS texture capture %s\n", test.c_str());
}
