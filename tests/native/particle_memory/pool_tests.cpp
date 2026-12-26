#include "pman_main.h"
#include "pman_force.h"
#include "cvardef.h"
#include "pman_misc.h"
#include "native_particle_phase.h"
#include "../../../src/cstrike/cl_dll/tri.h"

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <set>

namespace {

constexpr int expectedParticleSlots = 1875;
float clientTime = 1;
int overflowWarnings = 0;
int constructedParticles = 0;
int particleThinks = 0;
int particleDeaths = 0;
int particleDraws = 0;

void Require(bool condition, const char* description) {
    if (!condition) {
        std::fprintf(stderr, "Particle pool failure: %s\n", description);
        std::exit(EXIT_FAILURE);
    }
}

float ClientTime() {
    return clientTime;
}

void OutOfMemoryWarning(char*, ...) {
    ++overflowWarnings;
}

void Prepare(IParticleMan_Active& manager) {
    g_pParticleMan = &manager;
    gEngfuncs.GetClientTime = ClientTime;
    gEngfuncs.Con_DPrintf = OutOfMemoryWarning;
    g_lMaxParticleClassSize = 0;
    MaxParticleClassSize(0);
    manager.AddCustomParticleClassSize(static_cast<unsigned long>(sizeof(CPartSmokeGrenade)));
    manager.SetRender(1);
    Require(CMiniMem::Instance()->MaxBlockSize() >= static_cast<long>(sizeof(CPartSmokeGrenade)),
        "native largest registered particle class fits the actual pool block");
}

void Finish() {
    CMiniMem::Instance()->Reset();
    CMiniMem::Instance()->Shutdown();
}

void TestCapacity(IParticleMan_Active& manager) {
    std::set<char*> addresses;
    for (int index = 0; index < expectedParticleSlots; ++index) {
        char* memory = manager.RequestNewMemBlock(static_cast<int>(sizeof(CBaseParticle)));
        if (!memory) {
            std::fprintf(stderr, "Observed pool exhaustion after %d slots\n", index);
        }
        Require(memory != nullptr && addresses.insert(memory).second,
            "all 1875 logical slots own distinct native storage");
    }
    Require(CMiniMem::Instance()->PercentUsed() == 0, "existing statistic reports zero percent free when full");
    Require(manager.RequestNewMemBlock(static_cast<int>(sizeof(CBaseParticle))) == nullptr
        && overflowWarnings == 1, "pool exhaustion retains null and one diagnostic");
    manager.ResetParticles();
    Require(CMiniMem::Instance()->PercentUsed() == 100, "reset returns every active block to the free list");
    char* reused = manager.RequestNewMemBlock(static_cast<int>(sizeof(CBaseParticle)));
    Require(addresses.count(reused) == 1, "reset reuses the same pool-owned storage");
    std::printf("Actual particle slots: %zu\n", addresses.size());
}

#if !defined(_WIN32)
void TestCoreAllocation(IParticleMan_Active& manager) {
    const long freeBefore = CMiniMem::Instance()->PercentUsed();
    Require(CCoreTriangleEffect::operator new(sizeof(CCoreTriangleEffect) + 1) == nullptr,
        "native core rejects a mismatched class size before taking pool storage");
    Require(CCoreTriangleEffect::operator new(std::numeric_limits<std::size_t>::max()) == nullptr
        && CMiniMem::Instance()->PercentUsed() == freeBefore,
        "native core cannot truncate a maximum-size allocation into a valid block");
    std::set<void*> addresses;
    for (int index = 0; index < expectedParticleSlots; ++index) {
        void* memory = CCoreTriangleEffect::operator new(sizeof(CCoreTriangleEffect));
        Require(memory != nullptr && addresses.insert(memory).second,
            "core allocation returns each actual native pool block exactly once");
    }
    Require(CCoreTriangleEffect::operator new(sizeof(CCoreTriangleEffect)) == nullptr && overflowWarnings == 1,
        "native core pool exhaustion preserves its null result and one diagnostic");
    manager.ResetParticles();
    Require(CMiniMem::Instance()->PercentUsed() == 100, "core allocations reset to the same free pool");
}
#endif

class CountingParticle final : public CBaseParticle {
public:
    CountingParticle() {
        ++constructedParticles;
        m_flDieTime = 2;
    }

    bool CheckVisibility() override {
        return false;
    }

    void Think(float) override {
        ++particleThinks;
    }

    void Die() override {
        ++particleDeaths;
    }
};

void TestConstruction(IParticleMan_Active& manager) {
    manager.SetRender(0);
    CountingParticle* failed = new CountingParticle;
    Require(failed == nullptr && constructedParticles == 0, "render-disabled null allocation skips construction");
    manager.SetRender(1);
    CountingParticle* particle = new CountingParticle;
    Require(particle != nullptr && constructedParticles == 1,
        "actual manager constructs a native particle in its block");
    CMiniMem::Instance()->ProcessAll();
    Require(CMiniMem::Instance()->GetTotalParticles() == 1 && CMiniMem::Instance()->GetDrawnParticles() == 0
        && particleThinks == 1 && particleDeaths == 0, "one invisible active particle thinks without drawing");
    clientTime = 2;
    CMiniMem::Instance()->ProcessAll();
    Require(particleDeaths == 1 && CMiniMem::Instance()->PercentUsed() == 100,
        "ordinary death returns its actual block to the pool");
    CMiniMem::Instance()->ProcessAll();
    Require(CMiniMem::Instance()->GetTotalParticles() == 0, "next processing cycle reports no remaining particles");
    particle = new CountingParticle;
    Require(particle != nullptr, "allocate another live particle before reset");
    manager.ResetParticles();
    Require(particleDeaths == 1 && CMiniMem::Instance()->PercentUsed() == 100,
        "reset preserves its existing behavior of recycling storage without a Die callback");
}

class DyingVisibleParticle final : public CBaseParticle {
public:
    DyingVisibleParticle() {
        m_flDieTime = 2;
    }

    bool CheckVisibility() override {
        return true;
    }

    void Think(float) override {
        ++particleThinks;
    }

    void Draw() override {
        ++particleDraws;
    }

    void Die() override {
        ++particleDeaths;
    }
};

cl_entity_t* MissingLocalPlayer() {
    return nullptr;
}

cvar_t registeredVariable = {};

cvar_t* RegisterVariable(char*, char*, int) {
    return &registeredVariable;
}

void TestProcessing(IParticleMan_Active& manager) {
    gEngfuncs.GetLocalPlayer = MissingLocalPlayer;
    clientTime = 1;
    particleThinks = 0;
    particleDeaths = 0;
    DyingVisibleParticle* particle = new DyingVisibleParticle;
    Require(particle != nullptr, "allocate a visible particle");
    CMiniMem::Instance()->ProcessAll();
    Require(particleDraws == 1 && CMiniMem::Instance()->GetDrawnParticles() == 1,
        "a visible particle draws without a local player");
    clientTime = 2;
    CMiniMem::Instance()->ProcessAll();
    Require(particleDeaths == 1 && particleDraws == 1 && CMiniMem::Instance()->GetDrawnParticles() == 0
        && CMiniMem::Instance()->PercentUsed() == 100, "a particle that expires this frame is never drawn");

    ForceList forces;
    ForceMember* members[4] = {};
    for (ForceMember*& member : members) {
        member = forces.AddForceMember();
        Require(member != nullptr, "allocate a force");
    }
    members[0]->m_flDieTime = 1;
    members[2]->m_flDieTime = 1;
    members[3]->m_flDieTime = 1;
    forces.UpdateForce(clientTime);
    Require(forces.m_iElements == 1 && forces.pFirst == members[1] && forces.pLast == members[1]
        && forces.pCurrent == members[1] && !members[1]->m_pPrevious && !members[1]->m_pNext,
        "expired first, middle and last forces are unlinked");
    Require(forces.AddForceMember() != nullptr && forces.pLast->m_pPrevious == members[1] && forces.m_iElements == 2,
        "a force appends after expired forces were released");
    forces.ClearForceMembers();
    Require(forces.m_iElements == 0 && !forces.pFirst && !forces.pLast && !forces.pCurrent,
        "clearing forces resets the list");

    g_pParticleMan = nullptr;
    cl_enginefunc_t engine = gEngfuncs;
    engine.pfnRegisterVariable = RegisterVariable;
    manager.SetUp(&engine);
    Require(g_pParticleMan == &manager, "setup binds the particle manager before the first update");
}

int waterChecks = 0;

int WaterContents(float*, int*) {
    ++waterChecks;
    return CONTENTS_WATER;
}

void FlatAngleVectors(const float*, float* forward, float* right, float* up) {
    for (float* direction : {forward, right, up}) {
        std::fill(direction, direction + 3, 0.0f);
    }
}

// A rain drop looks for water; the splash it leaves only plays its frames once.
void TestFlags() {
    constexpr int frames = 4;
    constexpr int framesPerSecond = 10;
    constexpr float created = 1;
    constexpr float afterLastFrame = created + 0.65f;
    constexpr float lifetimeEnd = 5;
    gEngfuncs.PM_PointContents = WaterContents;
    gEngfuncs.pfnAngleVectors = FlatAngleVectors;
    const auto create = [&](int flag) {
        CBaseParticle* particle = new CBaseParticle;
        Require(particle != nullptr, "allocate a particle");
        clientTime = created;
        particle->InitializeSprite(Vector(0, 0, 0), Vector(0, 0, 0), nullptr, 1, 255);
        particle->m_iNumFrames = frames;
        particle->m_iFramerate = framesPerSecond;
        particle->m_flDieTime = lifetimeEnd;
        particle->SetCollisionFlags(flag);
        return particle;
    };
    CBaseParticle* splash = create(TRI_ANIMATEDIE);
    splash->Think(created);
    Require(waterChecks == 0 && splash->m_flDieTime == lifetimeEnd, "a splash in water plays its frames");
    splash->Think(afterLastFrame);
    Require(waterChecks == 0 && splash->m_flDieTime == afterLastFrame, "a splash ends after its last frame");

    CBaseParticle* drop = create(TRI_WATERTRACE);
    drop->Think(afterLastFrame);
    Require(waterChecks == 1 && drop->m_flDieTime == lifetimeEnd, "a drop looks for water and repeats its frames");

    const int flags[] = {TRI_COLLIDEWORLD, TRI_COLLIDEALL, TRI_COLLIDEKILL, TRI_SPIRAL, TRI_ANIMATEDIE, TRI_WATERTRACE};
    int combined = 0;
    for (const int flag : flags) {
        Require((flag & (flag - 1)) == 0 && (combined & flag) == 0, "every collision flag is a bit of its own");
        combined |= flag;
    }
}

void TestPhase() {
    using cse::particle_memory::SpiralAddressPhase;
    Require(SpiralAddressPhase(0) == 0 && SpiralAddressPhase(INT32_MAX) == INT32_MAX,
        "nonnegative Win32 phase bits retain their signed values");
    constexpr std::uint32_t signBit = std::uint32_t{1} << 31;
    Require(SpiralAddressPhase(signBit) == std::numeric_limits<std::int32_t>::min()
        && SpiralAddressPhase(UINT32_MAX) == -1, "high-bit Win32 phases retain the signed bit pattern");
#if UINTPTR_MAX > UINT32_MAX
    constexpr std::uintptr_t highAddressBits = std::uintptr_t{0x1234} << 32;
    for (const std::uint32_t low : {std::uint32_t{0}, std::uint32_t{17}, signBit, UINT32_MAX}) {
        Require(SpiralAddressPhase(highAddressBits | low) == SpiralAddressPhase(low),
            "native addresses with equal low 32 bits retain equal spiral phases");
    }
#endif
}

}

int main(int argc, char** argv) {
    Require(argc == 2, "select an actual pool scenario");
    if (std::strcmp(argv[1], "phase") == 0) {
        TestPhase();
    } else {
        IParticleMan_Active manager;
#if !defined(_WIN32)
        if (std::strcmp(argv[1], "core-allocation") == 0) {
            Prepare(manager);
            TestCoreAllocation(manager);
            Finish();
            return EXIT_SUCCESS;
        }
#endif
        if (std::strcmp(argv[1], "restart") == 0) {
            constexpr int cycles = 64;
            for (int cycle = 0; cycle < cycles; ++cycle) {
                Prepare(manager);
                Require(manager.RequestNewMemBlock(static_cast<int>(sizeof(CBaseParticle))) != nullptr,
                    "fresh pool instance can allocate after the previous instance detached");
                Finish();
            }
        } else {
            Prepare(manager);
            if (std::strcmp(argv[1], "capacity") == 0) {
                TestCapacity(manager);
            } else if (std::strcmp(argv[1], "exit-active") == 0) {
                Require(manager.RequestNewMemBlock(static_cast<int>(sizeof(CBaseParticle))) != nullptr,
                    "module lifetime owns an active block at process exit");
                std::puts("Actual particle pool exit-active passed");
                return EXIT_SUCCESS;
            } else if (std::strcmp(argv[1], "flags") == 0) {
                TestFlags();
            } else if (std::strcmp(argv[1], "processing") == 0) {
                TestProcessing(manager);
            } else {
                Require(std::strcmp(argv[1], "construction") == 0, "known pool scenario");
                TestConstruction(manager);
            }
            Finish();
        }
    }
    std::printf("Actual particle pool %s passed\n", argv[1]);
    return EXIT_SUCCESS;
}
