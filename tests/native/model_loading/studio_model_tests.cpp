// Runs the actual studio renderer and loader on damaged models and on bad run-time values.
#include "studio_renderer.inc"
#include "studio_loader.inc"
#include "studio_fixture.h"

#include <cassert>
#include <cstdarg>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <random>
#include <string>

#include "engine_strings.inc"
#include "studio_model_boundary.h"

namespace {

constexpr int kPlayerIndex = 1;
constexpr int kFrames[] = {0, 100, 255, 256};
const byte kNeutral[4] = {};
vec3_t kOrigin = {};

struct TestCase {
    const char* name;
    void (*run)();
};

model_t* model;
bool cached;

void Reset() {
    for (model_t& slot : slots) {
        auto* groups = reinterpret_cast<cache_user_t*>(slot.submodels);
        if (groups && slot.type == mod_studio) {
            for (int i = 0; i < MAXSTUDIOGROUPS; ++i) {
                std::free(groups[i].data);
            }
            std::free(groups);
        }
        std::free(slot.cache.data);
        slot = {};
    }
    files.clear();
    warnings = 0;
    repairs = 0;
    ResetBoundary();
    model = &slots[0];
    std::strcpy(model->name, "fixture.mdl");
}

void Load(const std::vector<unsigned char>& bytes, model_t* target = nullptr) {
    std::vector<unsigned char> input = bytes;
    target = target ? target : model;
    Mod_LoadStudioModel(target, input.data(), static_cast<int>(input.size()));
    assert(target->type == mod_studio && target->cache.data);
    pstudiohdr = static_cast<studiohdr_t*>(target->cache.data);
}

const studiohdr_t& Loaded() {
    return *static_cast<const studiohdr_t*>(model->cache.data);
}

template<class T>
const T& LoadedAt(int offset, int index = 0) {
    return *reinterpret_cast<const T*>(static_cast<const byte*>(model->cache.data) + offset + index * sizeof(T));
}

void Hulls(int sequence, int skipShield) {
    int count = 0;
    R_StudioHull(model, 10.0f, sequence, kOrigin, kOrigin, kOrigin, kNeutral, kNeutral, &count, nullptr, skipShield);
    assert(count >= 0 && count <= STUDIO_NUM_HULLS);
}

// Follows everything in the model that the engine follows.
void Exercise(int sequenceStep = 1) {
    pstudiohdr = static_cast<studiohdr_t*>(model->cache.data);
    const int sequences = std::max(pstudiohdr->numseq, 1);
    for (int i = 0; i < sequences; i += sequenceStep) {
        for (int frame : kFrames) {
            SV_StudioSetupBones(model, static_cast<float>(frame), i, kOrigin, kOrigin, kNeutral, kNeutral, -1, nullptr);
        }
        if (pstudiohdr->numbones > 0) {
            SV_StudioSetupBones(model, 77.0f, i, kOrigin, kOrigin, kNeutral, kNeutral, pstudiohdr->numbones - 1,
                nullptr);
        }
        r_cachestudio.value = cached ? 1.0f : 0.0f;
        Hulls(i, 0);
        Hulls(i, 1);
        ExerciseClientSequence(model, i);
    }
    ExerciseClientBodies(model);
}

void LoadAndExercise(const std::vector<unsigned char>& bytes) {
    Load(bytes);
    Exercise();
}

// The file is used with one or more fields repaired.
void Repaired(StudioFixture& fixture) {
    LoadAndExercise(fixture.bytes);
    assert(repairs == 1 && warnings == 0 && Loaded().numbones == fixture.Header().numbones);
}

// Nothing in the file is wrong, or what is wrong is harmless.
void Untouched(StudioFixture& fixture) {
    LoadAndExercise(fixture.bytes);
    assert(repairs == 0 && warnings == 0);
    AssertSameModel(fixture.bytes, *model);
}

// The model is replaced by an empty one.
void Rejected(StudioFixture& fixture) {
    LoadAndExercise(fixture.bytes);
    assert(warnings == 1 && Loaded().numbones == 0 && std::strcmp(Loaded().name, "bogus") == 0);
}

template<class Change>
void RepairedAfter(Change change) {
    StudioFixture fixture;
    change(fixture);
    Repaired(fixture);
}

template<class Change>
void UntouchedAfter(Change change) {
    StudioFixture fixture;
    change(fixture);
    Untouched(fixture);
}

const TestCase kCases[] = {
    {"valid model", [] {
        UntouchedAfter([](StudioFixture&) {});
    }},
    {"model name that fills its field", [] {
        // The length after the name ends it.
        StudioFixture fixture;
        std::memset(fixture.Header().name, 'n', sizeof(fixture.Header().name));
        Untouched(fixture);
    }},
    {"every table at its limit", [] {
        StudioFixture fixture(MAXSTUDIOBONES, true, "skin.bmp", MAXSTUDIOCONTROLLERS, STUDIO_NUM_HULLS);
        Untouched(fixture);
    }},
    {"too many bones", [] {
        StudioFixture fixture(200);
        Rejected(fixture);
    }},
    {"bone table outside the file", [] {
        StudioFixture fixture;
        fixture.Header().boneindex = 1 << 28;
        Rejected(fixture);
    }},
    {"cyclic bone parents", [] {
        RepairedAfter([](StudioFixture& fixture) {
            fixture.At<mstudiobone_t>(fixture.bone, 0).parent = 1;
        });
    }},
    {"bone parent outside the table", [] {
        RepairedAfter([](StudioFixture& fixture) {
            fixture.At<mstudiobone_t>(fixture.bone, 1).parent = 5000;
        });
    }},
    {"bone after its child", [] {
        UntouchedAfter([](StudioFixture& fixture) {
            fixture.At<mstudiobone_t>(fixture.bone, 1).parent = 3;
        });
    }},
    {"too many bone controllers", [] {
        StudioFixture fixture(4, true, "skin.bmp", 40);
        Repaired(fixture);
        assert(Loaded().numbonecontrollers == MAXSTUDIOCONTROLLERS);
    }},
    {"bone controller reference", [] {
        RepairedAfter([](StudioFixture& fixture) {
            fixture.At<mstudiobone_t>(fixture.bone, 1).bonecontroller[0] = 100000;
        });
    }},
    {"bone controller index", [] {
        RepairedAfter([](StudioFixture& fixture) {
            fixture.At<mstudiobonecontroller_t>(fixture.controller).index = -100000;
        });
    }},
    {"too many hitboxes", [] {
        StudioFixture fixture(4, true, "skin.bmp", 1, 200);
        Repaired(fixture);
        assert(Loaded().numhitboxes == STUDIO_NUM_HULLS);
    }},
    {"no hitboxes and a shield", [] {
        StudioFixture fixture(4, true, "skin.bmp", 1, 0);
        Untouched(fixture);
    }},
    {"negative hitbox count", [] {
        RepairedAfter([](StudioFixture& fixture) {
            fixture.Header().numhitboxes = -1;
        });
    }},
    {"hitbox bone", [] {
        RepairedAfter([](StudioFixture& fixture) {
            fixture.At<mstudiobbox_t>(fixture.hitbox).bone = 5000;
        });
    }},
    {"attachment bone", [] {
        RepairedAfter([](StudioFixture& fixture) {
            fixture.At<mstudioattachment_t>(fixture.attachment).bone = 5000;
        });
    }},
    {"attachment table outside the file", [] {
        RepairedAfter([](StudioFixture& fixture) {
            fixture.Header().attachmentindex = -4;
        });
        assert(Loaded().numattachments == 0);
    }},
    {"motion bone", [] {
        RepairedAfter([](StudioFixture& fixture) {
            mstudioseqdesc_t& sequence = fixture.At<mstudioseqdesc_t>(fixture.sequence);
            sequence.motiontype = STUDIO_X;
            sequence.motionbone = 1000;
        });
    }},
    {"sequence group number", [] {
        RepairedAfter([](StudioFixture& fixture) {
            fixture.At<mstudioseqdesc_t>(fixture.sequence).seqgroup = 40;
        });
    }},
    {"animation table outside the file", [] {
        RepairedAfter([](StudioFixture& fixture) {
            fixture.At<mstudioseqdesc_t>(fixture.sequence).animindex = 1 << 28;
        });
        const auto& sequence = LoadedAt<mstudioseqdesc_t>(Loaded().seqindex);
        assert(sequence.seqgroup == 0 && LoadedAt<mstudioanim_t>(sequence.animindex).offset[0] == 0);
    }},
    {"animation values outside the file", [] {
        RepairedAfter([](StudioFixture& fixture) {
            fixture.At<mstudioanim_t>(fixture.animation, 3).offset[4] = 65000;
        });
    }},
    {"sequence speed", [] {
        RepairedAfter([](StudioFixture& fixture) {
            fixture.At<mstudioseqdesc_t>(fixture.sequence).fps = std::numeric_limits<float>::quiet_NaN();
        });
    }},
    {"event table outside the file", [] {
        RepairedAfter([](StudioFixture& fixture) {
            mstudioseqdesc_t& sequence = fixture.At<mstudioseqdesc_t>(fixture.sequence);
            sequence.numevents = 100;
            sequence.eventindex = 1 << 28;
        });
    }},
    {"event options without an end", [] {
        RepairedAfter([](StudioFixture& fixture) {
            mstudioevent_t& event = fixture.At<mstudioevent_t>(fixture.event);
            std::memset(event.options, 'A', sizeof(event.options));
        });
    }},
    {"transition table outside the file", [] {
        RepairedAfter([](StudioFixture& fixture) {
            fixture.Header().numtransitions = 50000;
        });
        assert(Loaded().numtransitions == 0);
    }},
    {"transition node", [] {
        RepairedAfter([](StudioFixture& fixture) {
            fixture.At<mstudioseqdesc_t>(fixture.sequence).entrynode = 5000;
        });
        assert(LoadedAt<mstudioseqdesc_t>(Loaded().seqindex).entrynode == 0);
    }},
    {"body part base", [] {
        RepairedAfter([](StudioFixture& fixture) {
            fixture.At<mstudiobodyparts_t>(fixture.part).base = 0;
        });
        assert(LoadedAt<mstudiobodyparts_t>(Loaded().bodypartindex).base == 1);
    }},
    {"body part without models", [] {
        RepairedAfter([](StudioFixture& fixture) {
            fixture.At<mstudiobodyparts_t>(fixture.part).nummodels = 0;
        });
    }},
    {"too many vertices", [] {
        RepairedAfter([](StudioFixture& fixture) {
            fixture.At<mstudiomodel_t>(fixture.model).numverts = 1 << 28;
        });
    }},
    {"vertex and normal bones", [] {
        RepairedAfter([](StudioFixture& fixture) {
            fixture.bytes[fixture.vertexBone] = 200;
            fixture.bytes[fixture.normalBone] = 200;
        });
    }},
    {"triangle vertex", [] {
        RepairedAfter([](StudioFixture& fixture) {
            fixture.At<short>(fixture.triangle, 1) = -1000;
        });
    }},
    {"triangle normal", [] {
        RepairedAfter([](StudioFixture& fixture) {
            fixture.At<short>(fixture.triangle, 2) = -30000;
        });
    }},
    {"triangle commands without an end", [] {
        RepairedAfter([](StudioFixture& fixture) {
            fixture.At<short>(fixture.triangle) = 32767;
        });
    }},
    {"triangle commands outside the file", [] {
        RepairedAfter([](StudioFixture& fixture) {
            fixture.At<mstudiomesh_t>(fixture.mesh).triindex = 1 << 28;
        });
    }},
    {"mesh normal count", [] {
        RepairedAfter([](StudioFixture& fixture) {
            fixture.At<mstudiomesh_t>(fixture.mesh).numnorms = 30000;
        });
    }},
    {"mesh skin", [] {
        RepairedAfter([](StudioFixture& fixture) {
            fixture.At<mstudiomesh_t>(fixture.mesh).skinref = 100000;
        });
    }},
    {"skin texture", [] {
        RepairedAfter([](StudioFixture& fixture) {
            fixture.At<short>(fixture.skin) = 30000;
        });
    }},
    {"repair inside the textures", [] {
        // The size of a texture is checked before the repairs. A body part in its place has the model offset where the
        // texture has its height, and the repair of that offset would let the upload read far behind the file.
        StudioFixture fixture;
        fixture.Header().bodypartindex = fixture.texture;
        Rejected(fixture);
    }},
    {"triangles inside the textures", [] {
        // The loader replaces the pixel offset by the number of the texture, which would be another triangle command.
        StudioFixture fixture;
        fixture.At<mstudiomesh_t>(fixture.mesh).triindex =
            fixture.texture + static_cast<int>(offsetof(mstudiotexture_t, index)) + 2;
        Rejected(fixture);
    }},
    {"repairs that undo each other", [] {
        // The body part table lies on the bone names, so a repaired base would end a name again.
        StudioFixture fixture;
        fixture.Header().bodypartindex = fixture.bone;
        fixture.Header().numbodyparts = 6;
        LoadAndExercise(fixture.bytes);
        assert(repairs + warnings > 0);
    }},
    {"no sequences", [] {
        StudioFixture fixture;
        fixture.Header().numseq = 0;
        fixture.Header().seqindex = 0;
        fixture.Header().name[60] = STUDIO_X;
        Repaired(fixture);
        assert(LoadedAt<mstudioseqdesc_t>(Loaded().seqindex).numframes == 0);
    }},
    {"no sequences and a group file", [] {
        // The readers use the first sequence even though the model does not count it.
        StudioFixture fixture;
        fixture.Header().numseq = 0;
        mstudioseqdesc_t& sequence = fixture.At<mstudioseqdesc_t>(fixture.sequence);
        sequence.seqgroup = 1;
        sequence.animindex = 1 << 20;
        files["fixture01.mdl"] = fixture.bytes;
        Repaired(fixture);
        assert(LoadedAt<mstudioseqdesc_t>(Loaded().seqindex).seqgroup == 0);
    }},
    {"sequence group file", [] {
        StudioFixture fixture;
        fixture.At<mstudioseqdesc_t>(fixture.sequence, 1).seqgroup = 1;
        // The file has the layout of the model, so the same offsets are valid in it.
        files["fixture01.mdl"] = fixture.bytes;
        Untouched(fixture);
    }},
    {"sequence group file is missing", [] {
        StudioFixture fixture;
        fixture.At<mstudioseqdesc_t>(fixture.sequence, 1).seqgroup = 1;
        LoadAndExercise(fixture.bytes);
        assert(warnings == 1 && Loaded().numbones == fixture.Header().numbones);
        assert(LoadedAt<mstudioseqdesc_t>(Loaded().seqindex, 1).seqgroup == 0);
        assert(LoadedAt<mstudioseqdesc_t>(Loaded().seqindex, 0).animindex == fixture.animation);
    }},
    {"sequence group file is too short", [] {
        StudioFixture fixture;
        fixture.At<mstudioseqdesc_t>(fixture.sequence, 1).seqgroup = 1;
        files["fixture01.mdl"].resize(80);
        LoadAndExercise(fixture.bytes);
        assert(warnings == 1 && LoadedAt<mstudioseqdesc_t>(Loaded().seqindex, 1).seqgroup == 0);
    }},
    {"sequence group file disappears after the load", [] {
        StudioFixture fixture;
        fixture.At<mstudioseqdesc_t>(fixture.sequence, 1).seqgroup = 1;
        files["fixture01.mdl"] = fixture.bytes;
        Load(fixture.bytes);
        files.clear();
        Exercise();
    }},
    {"slot of a map is used for a model", [] {
        dmodel_t mapModels[4] = {};
        std::memset(mapModels, 0x55, sizeof(mapModels));
        model->type = mod_brush;
        model->submodels = mapModels;
        StudioFixture fixture;
        fixture.At<mstudioseqdesc_t>(fixture.sequence).seqgroup = 1;
        files["fixture01.mdl"] = fixture.bytes;
        Untouched(fixture);
    }},
    {"model is reloaded with another group file", [] {
        StudioFixture fixture;
        fixture.At<mstudioseqdesc_t>(fixture.sequence).seqgroup = 1;
        files["fixture01.mdl"] = fixture.bytes;
        LoadAndExercise(fixture.bytes);
        std::free(model->cache.data);
        model->cache.data = nullptr;
        files["fixture01.mdl"].resize(80);
        LoadAndExercise(fixture.bytes);
        assert(LoadedAt<mstudioseqdesc_t>(Loaded().seqindex).seqgroup == 0);
    }},
    {"bounds of an endless sequence", [] {
        // The size of a model comes from the unchecked file, and a server can ask a client for it.
        StudioFixture fixture;
        vec3_t mins;
        vec3_t maxs;
        assert(R_StudioComputeBounds(fixture.bytes.data(), static_cast<int>(fixture.bytes.size()), mins, maxs));
        mstudioseqdesc_t& sequence = fixture.At<mstudioseqdesc_t>(fixture.sequence);
        sequence.numframes = INT_MAX;
        fixture.At<mstudioanim_t>(fixture.animation).offset[0] = 0;
        assert(!R_StudioComputeBounds(fixture.bytes.data(), static_cast<int>(fixture.bytes.size()), mins, maxs));
    }},
    {"trace frame", [] {
        StudioFixture fixture;
        Load(fixture.bytes);
        for (float frame : {-1.0e9f, -300.0f, 1.0e9f, std::numeric_limits<float>::infinity(),
            std::numeric_limits<float>::quiet_NaN()}) {
            SV_StudioSetupBones(model, frame, 0, kOrigin, kOrigin, kNeutral, kNeutral, -1, nullptr);
        }
    }},
    {"trace sequence", [] {
        StudioFixture fixture;
        Load(fixture.bytes);
        for (int sequence : {-1000000, -1, 2, 1000000}) {
            Hulls(sequence, 0);
        }
    }},
#include "studio_client_cases.inc"
};

std::vector<unsigned char> ReadFile(const std::string& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
}

// Serves the group and texture files that belong to a model of an installed game.
void ServeCompanions(const std::string& path, const std::vector<unsigned char>& bytes) {
    studiohdr_t header;
    std::memcpy(&header, bytes.data(), sizeof(header));
    const std::string stem = path.substr(0, path.size() - 4);
    for (int i = 1; i < header.numseqgroups && i < MAXSTUDIOGROUPS; ++i) {
        mstudioseqgroup_t group;
        const std::size_t offset = header.seqgroupindex + i * sizeof(group);
        if (header.seqgroupindex < 0 || offset + sizeof(group) > bytes.size()) {
            break;
        }
        std::memcpy(&group, bytes.data() + offset, sizeof(group));
        char suffix[16];
        std::snprintf(suffix, sizeof(suffix), "%02d.mdl", i);
        auto data = ReadFile(stem + suffix);
        if (!data.empty()) {
            files[std::string(group.name, strnlen(group.name, sizeof(group.name)))] = std::move(data);
        }
    }
    auto textures = ReadFile(stem + "T.mdl");
    if (textures.empty()) {
        textures = ReadFile(stem + "t.mdl");
    }
    if (!textures.empty()) {
        files["fixtureT.mdl"] = std::move(textures);
    }
}

void Mutate(std::vector<unsigned char>& bytes, std::mt19937& random) {
    static const int kSpecialValues[] = {0, -1, 1, 4, 8, 9, 16, 127, 128, 129, 200, 256, 32767, -32768, 65535, 100000,
        INT_MAX, INT_MIN, 0x7fc00000};
    constexpr std::size_t kFirstCount = offsetof(studiohdr_t, flags);
    const int changes = 1 + random() % 3;
    for (int i = 0; i < changes; ++i) {
        std::size_t offset = random() % 3 == 0 ? kFirstCount + random() % (sizeof(studiohdr_t) - kFirstCount) :
            random() % bytes.size();
        if (random() % 3 == 0) {
            bytes[offset] = static_cast<unsigned char>(random());
            continue;
        }
        offset &= ~std::size_t{3};
        const int value = kSpecialValues[random() % std::size(kSpecialValues)];
        if (offset + sizeof(value) <= bytes.size()) {
            std::memcpy(bytes.data() + offset, &value, sizeof(value));
        }
    }
}

void RunMutated(std::vector<unsigned char> bytes, std::mt19937& random, int& used, int& refused) {
    const auto companions = files;
    Reset();
    files = companions;
    Mutate(bytes, random);
    for (auto& file : files) {
        if (random() % 4 == 0) {
            Mutate(file.second, random);
        }
    }
    try {
        Load(bytes);
    } catch (const LoaderError&) {
        ++refused; // The existing checks of the header and the textures.
        return;
    }
    ++used;
    const int step = std::max(1, Loaded().numseq / 6);
    try {
        Exercise(step);
    } catch (const LoaderError&) {
        ++refused; // A damaged texture companion.
    }
}

void Mutations(int count) {
    std::mt19937 random(1);
    int used = 0;
    int refused = 0;
    for (int i = 0; i < count; ++i) {
        Reset();
        StudioFixture fixture(4, i % 4 != 0);
        fixture.At<mstudioseqdesc_t>(fixture.sequence, 1).seqgroup = i % 2;
        fixture.At<mstudioseqdesc_t>(fixture.sequence).numblends = i % 10;
        files["fixture01.mdl"] = fixture.bytes;
        files["fixtureT.mdl"] = StudioFixture::Companion().bytes;
        RunMutated(fixture.bytes, random, used, refused);
    }
    std::printf("PASS %d damaged models used, %d refused\n", used, refused);
}

// Reads paths from the standard input. Stock models must load without a repair, a rejection or a changed byte.
int Corpus(int mutations, unsigned int seed) {
    std::mt19937 random(seed);
    int models = 0;
    int changed = 0;
    int used = 0;
    int refused = 0;
    std::string path;
    while (std::getline(std::cin, path)) {
        const auto bytes = ReadFile(path);
        studiohdr_t header;
        if (bytes.size() < sizeof(header)) {
            continue;
        }
        std::memcpy(&header, bytes.data(), sizeof(header));
        if (header.id != IDSTUDIOHEADER || header.version != STUDIO_VERSION) {
            continue;
        }
        Reset();
        ServeCompanions(path, bytes);
        Load(bytes);
        ++models;
        if (repairs != 0 || warnings != 0 || !SameModel(bytes, *model)) {
            ++changed;
            std::printf("CHANGED %s: %s\n", path.c_str(), lastMessage.c_str());
        }
        if (mutations == 0) {
            Exercise();
        }
        const auto companions = files;
        for (int i = 0; i < mutations; ++i) {
            files = companions;
            RunMutated(bytes, random, used, refused);
        }
    }
    std::printf("%s %d models, %d changed; %d damaged copies used, %d refused\n", changed ? "FAIL" : "PASS", models,
        changed, used, refused);
    return changed != 0;
}

} // namespace

int main(int argc, char** argv) {
    InitializeBoundary();
    if (argc > 1 && std::strcmp(argv[1], "corpus") == 0) {
        return Corpus(argc > 2 ? std::atoi(argv[2]) : 0, argc > 3 ? std::atoi(argv[3]) : 1);
    }
    if (argc > 1 && std::strcmp(argv[1], "list") == 0) {
        for (const TestCase& test : kCases) {
            std::puts(test.name);
        }
        return 0;
    }
    for (const TestCase& test : kCases) {
        if (argc > 1 && std::strcmp(argv[1], test.name) != 0) {
            continue;
        }
        std::printf("CASE %s\n", test.name);
        std::fflush(stdout);
        for (bool useCache : {false, true}) {
            cached = useCache;
            Reset();
            test.run();
        }
    }
    if (argc == 1) {
        constexpr int kMutations = 20000;
        Mutations(kMutations);
    }
    Reset();
    std::puts("PASS studio models");
    return 0;
}
