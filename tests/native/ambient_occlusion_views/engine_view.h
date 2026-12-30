#pragma once

// The engine functions that draw a view, unchanged, over a small map: a room with a sky, water and a crate, and
// entities of every kind that a view can show. The names of the graphics API go to the renderer's own recorder.

#include <array>
#include <string>
#include <vector>

namespace occlusion_views {

// What a view can show besides the world, by the name that its draws have in the log.
struct Things {
    // The order of the engine's list of visible entities.
    std::vector<std::string> names = {"glass", "player", "door", "carried weapon", "sprite", "pool", "fence",
        "crate", "glow"};
};

struct Settings {
    // What stands for the decision of the server and the player.
    bool allowed = true;
    bool highQuality = true;
    // Of the shade, or negative for the one of the game.
    float strength = -1.0f;
    // The marks of smooth colors and light around a view.
    bool smoothColors = false;
    // Another color for everything that is drawn after the shade and hides what is behind it.
    bool otherColors = false;
};
extern Settings settings;

enum class Fog {
    None,
    Flat,
    Matched,
    Free,
};

// Creates the textures and the map for a window of this size. The graphics API must be connected.
void SetUp(int width, int height);
void SetThings(const Things& things);
// The fog that the server of this map has.
void SetServerFog(Fog fog);
// What the game decides about the fog of the next view while it draws one: density 0 is no fog.
void SetGameFog(float density);
void SetWaterLevel(int level);
void ShowWorldWater(bool shown);
void SetDrawEntities(bool on);
// Views then take turns with two halves of the depth range, one of them reversed, and never clear it.
void SetDepthTrick(bool on);
// The next view ends with an exception while its world is drawn.
void FailNextWorld();
void SetEye(const std::array<float, 3>& eye, const std::array<float, 3>& angles);

enum class ViewKind {
    Main,
    Inset,            // A second view of the frame.
    EnvironmentMap,
    DeveloperOverview,
    OnlyClientDraws,  // The overview of the client library.
};
void DrawView(ViewKind kind = ViewKind::Main);

// The color that the last water has left for a view under water: red, green, blue and density.
std::array<int, 4> WaterShift();
std::array<int, 3> WaterColor();

// What each view has done, in order. Draws without a break between them count once.
void AddEvent(const std::string& event);
std::vector<std::string> TakeEvents();
// The name of the sky, water or glass that the next polygon of the engine shows, or empty.
std::string NameOfTexture();
// The name of the wall or brush model with this polygon.
std::string NameOfSurface(const void* polygon);

} // namespace occlusion_views
