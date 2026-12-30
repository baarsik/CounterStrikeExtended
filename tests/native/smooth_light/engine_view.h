#pragma once

// The engine functions that light and draw a map, unchanged and without a graphics card. The names of the graphics API
// go to stand-ins that keep the textures.

#include "map_light.h"
#include "render/smooth_color.h"
#include "smooth_light_page.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace view_test {

using cse::render::SmoothColor;

constexpr int LuxelsPerPage = 128; // Along each axis.
// The small map of the tests that do not bring one.
constexpr int WallCount = 60;      // Of the world, all in one plane and more than one page can hold.
constexpr int BoxFaces = 3;        // Of the brush model behind them.
constexpr int SurfaceCount = WallCount + BoxFaces;

struct Texture {
    int internalFormat = 0;
    int width = 0;
    int height = 0;
    unsigned format = 0;
    unsigned type = 0;
    std::vector<std::uint32_t> texels;

    bool operator==(const Texture& other) const {
        return internalFormat == other.internalFormat && width == other.width && height == other.height
            && format == other.format && type == other.type && texels == other.texels;
    }
};

// Something that a view has drawn.
struct Draw {
    std::string what;
    SmoothColor mark;
    int surface = -1;                 // Of the map.
    std::vector<std::uint32_t> light; // The texels of the surface in the bound page at that moment.
};

struct Place {
    float x;
    float y;
    float z;
};

struct Settings {
    float smoothLight = 1.0f;
    float effectQuality = 1.0f;
    float lightInAlpha = 0.0f; // gl_monolights
    float gamma = 2.2f;
    float dynamicLight = 1.0f; // r_dynamic
};

// Starts a renderer with a map whose stored light depends on the seed. Without a renderer the engine uses OpenGL.
void Start(bool withRenderer, bool tenBits, const Settings& settings, int seed = 0);
// Can draw a map only if all surfaces lie in its first plane.
void Start(bool withRenderer, bool tenBits, const Settings& settings, const light_test::StoredMap& stored);
// A new map is lit with the normal light style, like in the engine.
void ChangeMap(int seed);
void Change(const Settings& settings);
// The renderer finds out while it draws that it cannot use the shaders of smooth colors and light.
void FailShaders();
// The renderer cannot create them.
void FailPreparation();
// How often the engine asked for them.
int TakePreparations();
// Builds the light again while no map is loaded.
void BuildWithoutMap();

// Where the walls are. Wall 0 has its first luxel at the lowest y and z.
Place WallCenter(int wall);
void SetMovingLight(bool on, Place place = {}, float radius = 150.0f);
void SetLightStyle(int brightness);
void SetOneLightStyle(int style, int brightness);
// A hidden wall is behind something and not drawn.
void HideWalls(bool hidden);
// Turns the player, so that the walls are outside the picture.
void LookAway(bool away);
// Draws the walls although no visible part of the map holds them, so that the early update does not find them.
void MissWalls(bool missed);
enum class BoxKind {
    Solid,
    Grating, // With holes in its texture.
    Glass,
};
// Each place shows the brush model once.
void SetBoxes(const std::vector<Place>& places, BoxKind kind = BoxKind::Solid);
// A color filter takes the place of the light.
void SetColorFilter(bool on);

enum class ViewKind {
    Player,
    EnvironmentMap,
    DeveloperOverview,
    OnlyClientDraws,
};
// One picture can have several views.
void DrawView(ViewKind kind = ViewKind::Player);
std::vector<Draw> TakeDraws();
// Runs only the early update of a view. Returns whether it left everything that decides what is drawn as it was.
bool UpdateWorldOnlyReads();

// The light pages on the graphics card, only those in use.
std::vector<Texture> Pages();
// The part of its page that a surface has. Empty for sky, water and other surfaces without a place in a page.
std::vector<std::uint32_t> LightOf(int surface);
// Where a surface lies in the light pages, in luxels.
struct PagePlace {
    int page;
    int left;
    int top;
    int width;
    int height;

    bool operator==(const PagePlace& other) const {
        return page == other.page && left == other.left && top == other.top && width == other.width
            && height == other.height;
    }

    bool operator!=(const PagePlace& other) const {
        return !(*this == other);
    }
};
// Of all surfaces that have one, in the order in which the engine placed them.
std::vector<PagePlace> PagePlaces();
// Places a block that belongs to no surface. BuildWithoutMap empties the pages.
PagePlace PlaceBlock(int width, int height);
// What the page writer should get for a surface with the light styles of this moment and without moving lights: also
// the luxels just outside it, from the surfaces that the engine finds beside it.
std::vector<cse::smoothlight::Luxel> LightAround(int surface);
// What finding the surfaces beside each other costs for the map.
struct BorderCost {
    double milliseconds; // The best of several times.
    std::size_t bytes;
    int runs; // Parts of borders that other surfaces have.
};
BorderCost MeasureBorders();
// How often the engine has looked for them.
int TakeBorderSearches();
struct Uploads {
    int whole = 0;
    int parts = 0;
    int mostPartsOfAPage = 0;
};
Uploads TakeUploads();
// How often the early update went through the map to find surfaces with old light.
int TakeSearches();
// How often the draws of the view were marked, also with Off.
int TakeMarkCalls();
// The light coordinates of all corners, which decals and the radar rely on.
std::vector<float> LightCoordinates();
int WidthOf(int surface);
bool OptionSupported();

} // namespace view_test
