// Loads any bytes as a studio model with the loader of the client or of the dedicated server, then follows everything
// in the model that the engine follows: bones, hit boxes, events, body parts, skins and triangles.
//
// The bytes after the length that the header names are the files next to the model: its textures and its animations.
#include "r_studio.cpp"
#include "l_studio.cpp"
#include "studio_fixture.h"

#include <algorithm>
#include <cassert>
#include <cstdarg>
#include <cstdint>
#include <map>
#include <string>

#include "strings.inc"

// These two stand-ins of the suite do not fit here: the pixels are read, and both ways to draw are used.
#define GL_LoadTexture IgnoreLoadTexture
#define UsingGpu IgnoreGpu
#include "studio_model_boundary.h"
#undef GL_LoadTexture
#undef UsingGpu

namespace {
constexpr const char* ModelName = "fixture.mdl";
constexpr const char* TexturesName = "fixtureT.mdl";
constexpr const char* AnimationsName = "fixture01.mdl";
volatile unsigned readBytes = 0;
bool usingGpu = false;
}

#if !defined(CSE_DEDICATED_ENGINE)
int GL_LoadTexture(char*, GL_TEXTURETYPE, int width, int height, byte* pixels, qboolean, int, byte* palette) {
    constexpr int PaletteBytes = 256 * 3;
    for (int index = 0; index < width * height; ++index) {
        readBytes = readBytes + pixels[index];
    }
    // The upload corrects the colors in place.
    palette[PaletteBytes - 1] = texgammatable[palette[PaletteBytes - 1]];
    // The number replaces a value in the model, so it is one that no table has room for.
    constexpr int TextureNumber = 5000;
    return TextureNumber;
}

namespace cse {
namespace render {
bool UsingGpu() {
    return usingGpu;
}

Status SubmitNativeIndexed(const std::vector<Vertex>& vertices, const std::vector<std::uint32_t>& indices,
    std::size_t lastVertex, bool) {
    if (!indices.empty()) {
        readBytes = readBytes + (vertices.at(lastVertex).position[0] > 0.0f);
    }
    for (const std::uint32_t index : indices) {
        readBytes = readBytes + (vertices.at(index).position[0] > 0.0f);
    }
    return Status::Ok;
}
}
}
#endif

namespace {
void Reset() {
    Mod_FreeIncompleteStudioModels();
    for (model_t& slot : slots) {
        auto* groups = reinterpret_cast<cache_user_t*>(slot.submodels);
        if (groups && slot.type == mod_studio) {
            for (int index = 0; index < MAXSTUDIOGROUPS; ++index) {
                std::free(groups[index].data);
            }
            std::free(groups);
        }
        std::free(slot.cache.data);
        slot = {};
        if (&slot - slots >= kSlots) {
            break;
        }
    }
    files.clear();
    R_FlushStudioCache();
    ResetBoundary();
}

void Trace(model_t* model, const studiohdr_t& header) {
    constexpr int MaximumSequences = 6;
    const float frames[] = {0.0f, 100.0f, 255.0f, 256.0f};
    const byte middle[4] = {127, 127, 127, 127};
    vec3_t origin = {};
    vec3_t size = {16.0f, 16.0f, 36.0f};
    const int step = std::max(1, header.numseq / MaximumSequences);
    for (int sequence = 0; sequence < std::max(header.numseq, 1); sequence += step) {
        for (const float frame : frames) {
            SV_StudioSetupBones(model, frame, sequence, origin, origin, middle, middle, -1, nullptr);
        }
        if (header.numbones > 0) {
            SV_StudioSetupBones(model, frames[1], sequence, origin, origin, middle, middle, header.numbones - 1,
                nullptr);
        }
        for (const float cache : {0.0f, 1.0f}) {
            r_cachestudio.value = cache;
            for (const int skipShield : {0, 1}) {
                int hulls = 0;
                R_StudioHull(model, frames[1], sequence, origin, origin, size, middle, middle, &hulls, nullptr,
                    skipShield);
            }
        }
        ExerciseClientSequence(model, sequence);
    }
}

// The questions of the game library about an entity with this model.
void Ask(model_t* model, const studiohdr_t& header) {
    constexpr int MaximumAttachments = 8;
    static edict_t entity;
    entity = {};
    entity.v.flags = FL_CLIENT;
    entity.v.frame = 10.0f;
    ModelFrameCount(model);
#if !defined(CSE_DEDICATED_ENGINE)
    R_StudioBodyVariations(model);
#endif
    vec3_t position;
    int hulls = 0;
    SV_HullForStudioModel(&entity, vec3_origin, vec3_origin, position, &hulls);
    for (int index = 0; index < std::min(header.numattachments, MaximumAttachments); ++index) {
        GetAttachment(&entity, index, position, nullptr);
    }
    GetBonePosition(&entity, header.numbones - 1, position, nullptr);
}

void Use(model_t* model) {
    pstudiohdr = static_cast<studiohdr_t*>(model->cache.data);
    if (!pstudiohdr) {
        return;
    }
    Trace(model, *pstudiohdr);
    Ask(model, *pstudiohdr);
#if !defined(CSE_DEDICATED_ENGINE)
    r_studio_batch.value = 1.0f;
    r_shadows.value = 1.0f;
    for (const short skin : {0, 1}) {
        currententity->curstate.skin = skin;
        usingGpu = skin != 0;
        ExerciseClientBodies(model);
        R_StudioDrawModel(STUDIO_RENDER | STUDIO_EVENTS);
    }
#endif
}

// The engine allows so much work for the size of a model that a single input could take a second.
bool HasFewFrames(const std::vector<unsigned char>& bytes) {
    constexpr int MaximumFrames = 1000;
    if (bytes.size() < sizeof(studiohdr_t)) {
        return false;
    }
    studiohdr_t header;
    std::memcpy(&header, bytes.data(), sizeof(header));
    for (int index = 0; index < header.numseq; ++index) {
        const std::int64_t offset = header.seqindex + index * static_cast<std::int64_t>(sizeof(mstudioseqdesc_t));
        if (offset < 0 || offset + sizeof(mstudioseqdesc_t) > bytes.size()) {
            break;
        }
        mstudioseqdesc_t sequence;
        std::memcpy(&sequence, bytes.data() + offset, sizeof(sequence));
        if (sequence.numframes > MaximumFrames) {
            return false;
        }
    }
    return true;
}

std::vector<unsigned char> OtherFile(const std::uint8_t* data, std::size_t size) {
    if (size == 0) {
        return StudioFixture::Companion().bytes;
    }
    return std::vector<unsigned char>(data, data + size);
}
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    static const bool initialized = (InitializeBoundary(), true);
    constexpr std::size_t IdentifierBytes = 4;
    if (!initialized || size < IdentifierBytes) {
        return 0;
    }
    Reset();
    std::size_t modelBytes = size;
    constexpr std::size_t LengthOffset = offsetof(studiohdr_t, length);
    if (size >= LengthOffset + sizeof(int)) {
        int length;
        std::memcpy(&length, data + LengthOffset, sizeof(length));
        if (length > 0 && static_cast<std::size_t>(length) < size) {
            modelBytes = static_cast<std::size_t>(length);
        }
    }
    files[ModelName].assign(data, data + modelBytes);
    files[TexturesName] = OtherFile(data + modelBytes, size - modelBytes);
    files[AnimationsName] = files[TexturesName];

    model_t* model = &slots[0];
    std::strcpy(model->name, ModelName);
    std::vector<unsigned char> bytes = files[ModelName];
    if (HasFewFrames(bytes)) {
        // The server and the client compare the size of a model, which they take from the unchecked file.
        vec3_t mins;
        vec3_t maxs;
        R_StudioComputeBounds(bytes.data(), static_cast<int>(bytes.size()), mins, maxs);
    }
    try {
        Mod_LoadStudioModel(model, bytes.data(), static_cast<int>(bytes.size()));
        Use(model);
    } catch (const LoaderError&) {
        // The game closes with a message, for example when a texture is damaged.
    }
    Reset();
    return 0;
}
