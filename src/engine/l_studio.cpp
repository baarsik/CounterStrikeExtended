#include "gl_model.h"
#if !defined(CSE_DEDICATED_ENGINE)
#include "glquake.h"
#endif
#include "common.h"
#include "zone.h"
#include "engine_studio.h"
#include "sys.h"
#include "conprint.h"
#include "model_loading.h"
#include "studio_sanitize.h"

#include <cstdio>
#include <vector>

#if defined(CSE_DEDICATED_ENGINE)
extern byte texgammatable[256];
#endif

// Studio models keep their sequence group files and their texture companion in fields that brush models use for map
// data. What is left there belongs to the previous content of this slot, or was checked against the previous load.
static void ReleaseCompanionFiles(model_t* mod) {
    cache_user_t* groups = reinterpret_cast<cache_user_t*>(mod->submodels);
    if (mod->type != mod_studio) {
        mod->submodels = nullptr;
    } else if (groups) {
        for (int group = 0; group < MAXSTUDIOGROUPS; ++group) {
            if (groups[group].data) {
                Cache_Free(&groups[group]);
            }
        }
    }
    mod->texinfo = nullptr;
}

// Models that were loaded without something their files lacked. The next server may send the missing file.
static std::vector<model_t*> incompleteModels;

void Mod_FreeIncompleteStudioModels() {
    for (model_t* mod : incompleteModels) {
        if (mod->type == mod_studio && mod->cache.data) {
            Cache_Free(&mod->cache);
        }
    }
    incompleteModels.clear();
}

// The renderers and the game load sequence groups on demand and do not check them, so check the files here.
static bool CheckSequenceGroups(const model_t* mod, cse::studio::ModelSanitizer& model, bool& incomplete) {
    for (int group = 1; group < MAXSTUDIOGROUPS; ++group) {
        if (!model.UsesGroup(group)) {
            continue;
        }
        mstudioseqgroup_t record = model.Group(group);
        int bytes = 0;
        byte* data = record.name[0] ? COM_LoadFileForMe(record.name, &bytes) : nullptr;
        if (!model.CheckGroup(group, data, bytes)) {
            Con_Printf("Model %s: sequence file %s is missing or damaged\n", mod->name, record.name);
            incomplete = true;
        }
        if (data) {
            COM_FreeFile(data);
        }
    }
    return model.FinishGroups();
}

/*
=================
Mod_LoadEmptyStudioModel

Stands in for content that cannot be used: nothing is drawn or hit, and the game goes on.
=================
*/
void Mod_LoadEmptyStudioModel(model_t* mod) {
    studiohdr_t header;
    int allocationBytes;
    ModelLoading::EmptyStudio(header, allocationBytes);
    ReleaseCompanionFiles(mod);
    mod->type = mod_studio;
    mod->flags = header.flags;
    Cache_Alloc(&mod->cache, allocationBytes, mod->name);
    if (mod->cache.data) {
        std::memcpy(mod->cache.data, &header, sizeof(header));
    }
}

/*
=================
Mod_LoadStudioModel
=================
*/
void Mod_LoadStudioModel(model_t* mod, void* buffer, int fileBytes) {
    studiohdr_t header;
    int allocationBytes;
    if (!ModelLoading::Studio(buffer, fileBytes, header, allocationBytes)) {
        Con_Printf("Model %s is invalid or truncated and will not be drawn\n", mod->name);
        Mod_LoadEmptyStudioModel(mod);
        incompleteModels.push_back(mod);
        return;
    }

    byte* input = static_cast<byte*>(buffer);
    // Keep the historical writable-buffer fallback and hardware texture-index replacement.
    std::memcpy(input, &header, sizeof(header));

    // Everything behind the texture data offset is replaced or dropped below.
    const int retainedBytes = header.textureindex ? header.texturedataindex : header.length;
    cse::studio::ModelSanitizer sanitizer(input, retainedBytes, allocationBytes);
    bool incomplete = false;
    if (!sanitizer.Run() || !CheckSequenceGroups(mod, sanitizer, incomplete) ||
        !ModelLoading::NativeAllocation(0, 1, static_cast<std::size_t>(sanitizer.AllocationBytes()),
            cse::memory::MaximumCachePayloadBytes)) {
        Con_Printf("Model %s is damaged and will not be drawn (%s)\n", mod->name,
            sanitizer.Reason() ? sanitizer.Reason() : "size");
        Mod_LoadEmptyStudioModel(mod);
        incompleteModels.push_back(mod);
        return;
    }
    if (sanitizer.Repairs()) {
        Con_DPrintf("Model %s: ignored %d bad values (first: %s)\n", mod->name, sanitizer.Repairs(),
            sanitizer.Reason());
    }
    header = sanitizer.Header();
    if (incomplete) {
        incompleteModels.push_back(mod);
    }

    ReleaseCompanionFiles(mod);
    mod->type = mod_studio;
    mod->flags = header.flags;
    Cache_Alloc(&mod->cache, static_cast<int>(sanitizer.AllocationBytes()), mod->name);
    byte* output = static_cast<byte*>(mod->cache.data);
    if (!output) {
        return;
    }

#if defined(CSE_DEDICATED_ENGINE)
    if (header.textureindex) {
        std::memcpy(output, input, header.texturedataindex);
        const byte* source = input + header.texturedataindex;
        byte* destination = output + header.texturedataindex;
        for (int i = 0; i < header.numtextures; ++i) {
            const std::size_t textureOffset = header.textureindex +
                static_cast<std::size_t>(i) * sizeof(mstudiotexture_t);
            mstudiotexture_t texture = ModelLoading::Read<mstudiotexture_t>(input + textureOffset);
            const int pixels = texture.width * texture.height;
            texture.index = static_cast<int>(destination - output);
            std::memcpy(output + textureOffset, &texture, sizeof(texture));
            std::memcpy(destination, source, pixels);
            source += pixels;
            destination += pixels;
            for (std::size_t color = 0; color < ModelLoading::PaletteEntries; ++color) {
                const word channels[ModelLoading::ExpandedPaletteChannels] = {
                    texgammatable[source[0]], texgammatable[source[1]], texgammatable[source[2]], 0
                };
                // Odd-sized textures legitimately leave this expanded word palette unaligned.
                std::memcpy(destination, channels, sizeof(channels));
                source += ModelLoading::PaletteChannels;
                destination += sizeof(channels);
            }
        }
    } else {
        std::memcpy(output, input, header.length);
    }
    sanitizer.FinishCopy(output);
#else
    if (header.textureindex) {
        for (int i = 0; i < header.numtextures; ++i) {
            const std::size_t textureOffset = header.textureindex +
                static_cast<std::size_t>(i) * sizeof(mstudiotexture_t);
            mstudiotexture_t texture = ModelLoading::Read<mstudiotexture_t>(input + textureOffset);
            char name[256];
            snprintf(name, sizeof(name), "%s%.*s", mod->name, static_cast<int>(sizeof(texture.name)), texture.name);
            byte* pixels = input + texture.index;
            byte* palette = pixels + texture.width * texture.height;
            texture.index = GL_LoadTexture(name, GLT_STUDIO, texture.width, texture.height, pixels,
                !(texture.flags & STUDIO_NF_NOMIPS), (texture.flags & STUDIO_NF_MASKED) != 0, palette);
            std::memcpy(input + textureOffset, &texture, sizeof(texture));
        }
    }
    // Texture-load callbacks can relocate or evict the cache allocation.
    output = static_cast<byte*>(mod->cache.data);
    if (!output) {
        return;
    }
    std::memcpy(output, input, allocationBytes);
    sanitizer.FinishCopy(output);
#endif
}
