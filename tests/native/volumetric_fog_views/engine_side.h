#pragma once

// The engine around volumetric fog: the production code that draws a view, with stand-ins for the graphics API, the
// renderer and the light of a map.

#include "render/fog_grid.h"
#include "render/native/volumetric_fog_renderer.h"
#include "volumetric_fog_bake.h"

#include <array>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

struct cvar_s;
typedef struct cvar_s cvar_t;

namespace fog_views {

struct World;

// cl_effect_quality and cl_cse_volumetric_fog.
extern cvar_t* effectQuality;
extern cvar_t* fogSetting;

inline void Require(bool condition, const std::string& what) {
    if (!condition) {
        throw std::runtime_error(what);
    }
}

// The size of the window.
constexpr int kWidth = 1280;
constexpr int kHeight = 720;

// The client library. -----------------------------------------------------------

void ConnectClientLibrary();
// What the library does near the end of every view.
void SetClientFog();
// From the game's own message.
void SetGameFog(const std::array<float, 3>& color, float density);

// The engine. ------------------------------------------------------------------

enum class Threading {
    Inline,
    Threaded,
};

// With a GPU renderer or, like on OpenGL, without.
void StartEngine(bool withRenderer = true, Threading threading = Threading::Inline);
void StopEngine();
void StartRenderer();
void StopRenderer();

// What a new map or a disconnect forgets.
void ClearMap();
// Between the server's decision and the first view.
void LoadWorld(World& world);
// Both of them, with the decision of a server. A null policy stands for single-player.
void Join(World& world, const char* policy, const char* fogLine);

// Of the eyes: 1 feet, 2 waist, 3 under water. The library can still have the level of the last view.
void SetWaterLevel(int level, int levelOfLibrary);
void SetWaterLevel(int level);

void SetDeveloperOverview(bool on);

// One view, from the clearing of the screen to the weapon.
void DrawView();

// The fog of the graphics API and the grid that a draw gets.
struct FogState {
    bool on = false;
    // Whether the curve is the one of the server's fog.
    bool squared = false;
    float density = 0.0f;
    std::array<float, 4> color{};
};

struct Draw {
    std::string what;
    FogState fog;
    cse::render::FogGrid mark = cse::render::FogGrid::None;
    // What the renderer's grid has fog for, or null, and how often it had been filled.
    const cse::volfog::FogMap* grid = nullptr;
    int fills = 0;
};

// Since the last call.
std::vector<Draw> TakeDraws();
// Of the renderer and of the light, in order.
std::vector<std::string> TakeEvents();
std::string TakeConsoleText();
std::vector<cse::volfog::FogViewFrame> TakeFrames();

FogState CurrentFog();
void SetFog(const FogState& fog);

struct Projection {
    std::array<int, 4> viewport;
    std::array<double, 6> frustum;
};
// Of the last view.
Projection LastProjection();

// The renderer. ----------------------------------------------------------------

void FailPreparing(bool fails);
void FailFilling(bool fails);
int LiveRenderers();
// With a render thread, its work waits between the two calls.
void HoldRenderThread();
void ReleaseRenderThread();
void WaitForRenderThread();

// The light of a map. ----------------------------------------------------------

struct Bake {
    cse::volfog::MapCopy map;
    cse::fog::Fog fog;
    float sunCell;
};
// All that have started since StartEngine.
const std::vector<Bake>& Bakes();
bool IsBaking();
// The result of the last one. A later one starts from nothing.
const cse::volfog::FogMap* FinishBake();
void FailBake();

double Now();
// Called for each pause of the waiting engine.
void WhenPaused(std::function<void()> work);
int Pauses();

} // namespace fog_views
