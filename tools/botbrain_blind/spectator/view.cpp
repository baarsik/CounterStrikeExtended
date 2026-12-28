// Stands in front of a game module, which lies unchanged beside it as real.dylib, and lets a spectator see bots'
// weapon kick as he sees people's. The engine writes the view with the kick into a player's angles after each move,
// but not for bots, whose fixangle no message ever clears. This writes the same value for them, into pev->angles
// alone: a bot looks and aims by v_angle, which stays as it was. Every other name is that of the real module.
//
// People's commands come over a network, so what a recording holds of them at a time is a little older than that time,
// by an amount that changes from frame to frame: at a steady run they are some 6 ms ahead or behind.
// Bots' commands run with the server's frames. They are therefore sent out as they were a random time ago, up to what
// each has drawn for the game. Nothing in the game itself changes, only what a spectator is sent.
#include "extdll.h"
#include "util.h"
// The engine's own header has plain arrays for vectors.
#undef vec3_t
#include "pm_defs.h"
#include "entity_state.h"
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <dlfcn.h>
#include <random>
#include <string>
#include <unordered_map>

namespace {
DLL_FUNCTIONS real;

// When the frame under way began, by the Mac's clock: the games run at its pace.
double frameTime = 0.0;

struct Moment {
    double time = 0.0;
    Vector origin;
    Vector angles;
};
struct Past {
    std::array<Moment, 32> moments;
    unsigned int count = 0;
    float most = 0.0f;
};
// The most a bot is behind, in seconds: over 14 public recordings the spread at a steady run is 4.3 to 8.2 ms for
// eight in ten people. A lag anywhere from none to the most has a spread of 0.29 of the most.
constexpr float LeastMost = 0.016f;
constexpr float MostMost = 0.028f;
// Farther from one command to the next is a new life or round.
constexpr float Leap = 40.0f;
// Commands further apart than this, in seconds, are not joined.
constexpr float LongestStep = 0.2f;
// Farther than this from his last command's place a bot was moved since.
constexpr float MovedSince = 1.0f;
// The game keeps a third of the view's pitch in a player's angles, with the other sign.
constexpr double PitchScale = 3.0;
std::unordered_map<const edict_t *, Past> pasts;
std::mt19937 chance { std::random_device {}() };
// The angles after the move under way: the engine calls PM_Move, the player's PostThink and CmdEnd one after another.
Vector moved;
bool alive = false;

void Move(struct playermove_s *move, qboolean server) {
    real.pfnPM_Move(move, server);
    moved = Vector(move->angles[0], move->angles[1], move->angles[2]);
    alive = !move->dead;
}

void EndCommand(const edict_t *player) {
    real.pfnCmdEnd(player);
    entvars_t &values = const_cast<edict_t *>(player)->v;
    if (alive && (values.flags & FL_FAKECLIENT) && values.fixangle && values.deadflag == DEAD_NO) {
        values.angles = moved;
        values.angles.x = static_cast<float>(-moved.x / PitchScale);
    }
    alive = false;

    if (values.flags & FL_FAKECLIENT) {
        Past &past = pasts[player];
        past.moments[past.count % past.moments.size()] = { frameTime, values.origin, values.angles };
        past.count++;
    }
}

void StartFrame() {
    frameTime = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    real.pfnStartFrame();
}

float Turn(float from, float to) {
    return static_cast<float>(std::remainder(to - from, 360.0f));
}

int AddToFullPack(struct entity_state_s *state, int index, edict_t *entity, edict_t *host, int flags, int player,
    unsigned char *set) {
    const int added = real.pfnAddToFullPack(state, index, entity, host, flags, player, set);
    if (!added || !player || !(entity->v.flags & FL_FAKECLIENT) || entity->v.deadflag != DEAD_NO) {
        return added;
    }

    Past &past = pasts[entity];
    const unsigned int size = past.moments.size();
    if (past.count < size) {
        return added;
    }
    if (past.most == 0.0f) {
        past.most = std::uniform_real_distribution<float>(LeastMost, MostMost)(chance);
    }
    const double when = frameTime - std::uniform_real_distribution<float>(0.0f, past.most)(chance);
    const Moment *later = &past.moments[(past.count - 1) % size];
    // What the game has now is the last command's; it was moved since if it is elsewhere.
    if ((later->origin - entity->v.origin).Length() > MovedSince || later->time <= when) {
        return added;
    }
    for (unsigned int back = 2; back <= size; back++) {
        const Moment *earlier = &past.moments[(past.count - back) % size];
        if (later->time - earlier->time > LongestStep || later->time < earlier->time
            || (later->origin - earlier->origin).Length() > Leap) {
            return added;
        }
        if (earlier->time <= when) {
            const double between = later->time - earlier->time;
            const float part = between > 0.0 ? static_cast<float>((when - earlier->time) / between) : 1.0f;
            const Vector place = earlier->origin + (later->origin - earlier->origin) * part;
            for (int axis = 0; axis < 3; axis++) {
                state->origin[axis] = place[axis];
                state->angles[axis] = earlier->angles[axis];
            }
            state->angles[0] += Turn(earlier->angles.x, later->angles.x) * part;
            state->angles[1] += Turn(earlier->angles.y, later->angles.y) * part;
            return added;
        }
        later = earlier;
    }
    return added;
}

void *Real() {
    Dl_info own {};
    dladdr(reinterpret_cast<const void *>(&Move), &own);
    if (!own.dli_fname) {
        return nullptr;
    }
    std::string path = own.dli_fname;
    path = path.substr(0, path.find_last_of('/') + 1) + "real.dylib";
    return dlopen(path.c_str(), RTLD_NOW | RTLD_NOLOAD);
}
} // namespace

extern "C" __attribute__((visibility("default"))) int GetEntityAPI2(DLL_FUNCTIONS *table, int *version) {
    void *library = Real();
    const auto get = library ? reinterpret_cast<APIFUNCTION2>(dlsym(library, "GetEntityAPI2")) : nullptr;
    if (!get || get == GetEntityAPI2 || !get(table, version)) {
        std::fprintf(stderr, "spectator view: no real module\n");
        return 0;
    }
    real = *table;
    table->pfnPM_Move = Move;
    table->pfnCmdEnd = EndCommand;
    table->pfnStartFrame = StartFrame;
    table->pfnAddToFullPack = AddToFullPack;
    std::printf("spectator view: spectators see bots' weapon kick and an uneven clock\n");
    return 1;
}
