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
    // The same for bloom.
    bool bloomAllowed = false;
    // Whether the client library shows night vision, in any style.
    bool wantsNightVision = false;
    // Draws after everything else that is see-through, as the client library does.
    void (*smoke)() = nullptr;
    // Of the shade, or negative for the one of the game.
    float strength = -1.0f;
    // The marks of smooth colors and light around a view.
    bool smoothColors = false;
    // Another color for everything that is drawn after the shade and hides what is behind it.
    bool otherColors = false;
    // Takes the place of night vision, with the rectangle of the view.
    void (*nightVision)(int x, int y, int width, int height) = nullptr;
};
extern Settings settings;

enum class Fog {
    None,
    Flat,
    Matched,
    Free,
};

// Creates the textures and the map for a window of this size. The graphics API must be connected. With lamps the map
// also has one on a wall, "lamp", and one of each kind of entity: "lantern", which hides what is behind it, "shade",
// which does not, and the sprite "glow". SetThings chooses which of them the view shows.
void SetUp(int width, int height, bool hasLamps = false);
void SetThings(const Things& things);
// Where the sprite is. With a point of an entity's model it follows that, if the model has it.
void PlaceSprite(const std::array<float, 3>& origin, int owner = 0, int point = 0);
// The only point that any model has.
void SetAttachmentPoint(int owner, int point, const std::array<float, 3>& place);
// Moves an entity or turns it.
void PlaceEntity(const std::string& name, const std::array<float, 3>& origin, const std::array<float, 3>& angles);
// An entity that the server moves was at from and is at to since the last update. The view shows it on its way there.
void MoveEntity(const std::string& name, const std::array<float, 3>& from, const std::array<float, 3>& to);
void SetStrengthOf(const std::string& name, int amount, const std::array<int, 3>& color = {});
// The switch of an entity. Its lamps then show another texture.
void SwitchOff(const std::string& name, bool off);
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
// Each view but an inset begins a new frame of the game.
void DrawView(ViewKind kind = ViewKind::Main);

// Chooses the picture of a sprite with this name for the triangles that follow, as the client library does.
void ChooseSprite(const char* name);
void DrawTriangle();

// What the engine hands over for each sprite that is not see-through.
struct SpriteDraw {
    std::string name;
    std::array<float, 3> place;
    float strength = 1.0f;
};
// Those since the last time, in order.
std::vector<SpriteDraw> TakeSprites();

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
