#include "bloom_map.h"
#include "map_entities.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <limits>
#include <numeric>
#include <utility>

namespace cse {
namespace bloom {
namespace {

using mapentities::Entity;
using mapentities::EntityReader;
using mapentities::ReadNumber;
using mapentities::ReadNumbers;
using mapentities::ValueOf;

constexpr std::size_t kColors = 3;
constexpr float kWhite = 255.0f;
constexpr float kRedWeight = 0.299f;
constexpr float kGreenWeight = 0.587f;
constexpr float kBlueWeight = 0.114f;

constexpr double kDarkShare = 0.05;
constexpr double kMiddleShare = 0.5;
constexpr double kTopShare = 0.95;

// The texture of a lamp that is on. Those of lamps that are off end at 198 in the stock maps.
constexpr float kBrightTexture = 215.0f;
constexpr float kBrightLampGlass = 180.0f; // The mean of a texture beside the sprite of a glow
constexpr float kBrightSeeThrough = 150.0f; // and of one that is a little transparent.
// Every lamp has at least this light, or it is behind something or not in use.
constexpr float kLitLamp = 100.0f;
constexpr float kFullLight = 200.0f;
constexpr float kLargestFixture = 160.0f; // Units along an axis. A larger surface needs a better sign than its name.
constexpr float kGlowReach = 16.0f;       // Units from the sprite of a glow to what it belongs to.
constexpr float kLampReach = 48.0f;       // The same to the middle of a surface that is a lamp already.
// Bloom takes light only from brighter places.
constexpr float kLowestGlow = 0.55f;

constexpr float kSameSide = 0.5f; // The least cosine between the directions of two lamps that shine to the same side.
// A surface with more is no lamp. Finding the best corners takes time that grows with their square.
constexpr std::size_t kMostSurfaceCorners = 64;

// No stock map has more than 40 sprites of a glow. Each one is compared with every surface.
constexpr std::size_t kMostSprites = 512;
constexpr float kLargestCoordinate = 65536.0f;
constexpr double kLargestNumber = 1.0e9; // Of an entity. Its squares are still no trouble for a float.

// As the render modes of const.h.
constexpr int kNormal = 0;
constexpr int kTexture = 2;
constexpr int kGlow = 3;
constexpr int kAlpha = 4;
constexpr int kAdditive = 5;

float BrightnessOf(float red, float green, float blue) {
    return kRedWeight * red + kGreenWeight * green + kBlueWeight * blue;
}

struct Box {
    Place lowest{};
    Place highest{};
};

struct ModelUse {
    bool isDrawn = false;
    int mode = kNormal;
    float amount = 0.0f;
    Place origin{};
};

struct GlowSprite {
    Place place{};
    float brightness = 0.0f; // Of its own color, from 0 to 1.
};

struct Entities {
    std::vector<ModelUse> models;
    std::vector<GlowSprite> glows;
    bool hasSun = false;
    Place toSun{};
};

std::string LowerCase(std::string text) {
    for (char& character : text) {
        if (character >= 'A' && character <= 'Z') {
            character = static_cast<char>(character - 'A' + 'a');
        }
    }
    return text;
}

bool StartsWith(const std::string& text, std::initializer_list<const char*> starts) {
    return std::any_of(starts.begin(), starts.end(), [&text](const char* start) {
        return text.rfind(start, 0) == 0;
    });
}

bool HasPart(const std::string& text, std::initializer_list<const char*> parts) {
    return std::any_of(parts.begin(), parts.end(), [&text](const char* part) {
        return text.find(part) != std::string::npos;
    });
}

// Entities can place a model anywhere. A number that is none fails too.
bool IsSound(const Place& place) {
    return std::all_of(place.begin(), place.end(), [](float value) {
        return std::fabs(value) <= kLargestCoordinate;
    });
}

float ToFloat(double number) {
    return static_cast<float>(std::clamp(number, -kLargestNumber, kLargestNumber));
}

float FloatFrom(const std::string& text) {
    return ToFloat(ReadNumber(text));
}

Place PlaceFrom(const std::string& text) {
    double numbers[kColors] = {};
    ReadNumbers(text, numbers);
    return {ToFloat(numbers[0]), ToFloat(numbers[1]), ToFloat(numbers[2])};
}

void ReadModel(const Entity& entity, std::vector<ModelUse>& models) {
    const std::string model = ValueOf(entity, "model");
    if (model.size() < 2 || model[0] != '*') {
        return;
    }
    const double number = ReadNumber(model.substr(1));
    if (!(number >= 1.0) || number >= static_cast<double>(models.size())) {
        return;
    }
    ModelUse& use = models[static_cast<std::size_t>(number)];
    use.isDrawn = !StartsWith(ValueOf(entity, "classname"), {"trigger", "func_buy", "func_bomb", "func_ladder"});
    // Other numbers than those of the modes fit no rule.
    use.mode = static_cast<int>(std::clamp(ReadNumber(ValueOf(entity, "rendermode")), -1.0, kAdditive + 1.0));
    use.amount = FloatFrom(ValueOf(entity, "renderamt"));
    use.origin = PlaceFrom(ValueOf(entity, "origin"));
}

void ReadGlow(const Entity& entity, std::vector<GlowSprite>& glows) {
    const std::string name = ValueOf(entity, "classname");
    if (glows.size() >= kMostSprites || (name != "env_glow" && name != "env_sprite") ||
        !HasPart(LowerCase(ValueOf(entity, "model")), {"glow", "flare"})) {
        return;
    }
    const double mode = ReadNumber(ValueOf(entity, "rendermode"));
    GlowSprite glow;
    glow.place = PlaceFrom(ValueOf(entity, "origin"));
    if ((mode != kGlow && mode != kAdditive) || !IsSound(glow.place)) {
        return;
    }
    Place color = PlaceFrom(ValueOf(entity, "rendercolor"));
    if (color == Place{}) {
        // The game takes no color as white.
        color = {kWhite, kWhite, kWhite};
    }
    const float amount = FloatFrom(ValueOf(entity, "renderamt"));
    glow.brightness = BrightnessOf(color[0], color[1], color[2]) / kWhite * amount / kWhite;
    glows.push_back(glow);
}

Entities ReadEntities(std::string_view text, std::size_t models) {
    Entities entities;
    entities.models.resize(models);
    entities.models[0].isDrawn = true;
    EntityReader reader(text);
    Entity entity;
    while (reader.Next(entity)) {
        ReadModel(entity, entities.models);
        ReadGlow(entity, entities.glows);
        if (ValueOf(entity, "classname") == "light_environment") {
            const mapentities::LightTravel travel = mapentities::TravelOf(entity);
            entities.hasSun = travel.z < 0.0;
            entities.toSun = {static_cast<float>(-travel.x), static_cast<float>(-travel.y),
                static_cast<float>(-travel.z)};
        }
    }
    return entities;
}

struct Candidate {
    bool isDrawn = false;
    Box box;
    // Of what the surface shows, from 0 to 1.
    float brightness = 0.0f;
};

float SizeOf(const Box& box) {
    float size = 0.0f;
    for (std::size_t axis = 0; axis < box.lowest.size(); ++axis) {
        size = std::max(size, box.highest[axis] - box.lowest[axis]);
    }
    return size;
}

float DistanceTo(const Box& box, const Place& place) {
    float square = 0.0f;
    for (std::size_t axis = 0; axis < place.size(); ++axis) {
        const float outside = std::max({0.0f, box.lowest[axis] - place[axis], place[axis] - box.highest[axis]});
        square += outside * outside;
    }
    return std::sqrt(square);
}

float LengthOf(const Place& way) {
    return std::hypot(way[0], way[1], way[2]);
}

// Twice the area of the triangle.
float AreaBetween(const Place& a, const Place& b, const Place& c) {
    const Place first{b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    const Place second{c[0] - a[0], c[1] - a[1], c[2] - a[2]};
    return LengthOf({first[1] * second[2] - first[2] * second[1], first[2] * second[0] - first[0] * second[2],
        first[0] * second[1] - first[1] * second[0]});
}

class LampFinder {
public:
    explicit LampFinder(const MapCopy& copy) : map(copy), entities(ReadEntities(copy.entities, CountModels(copy))) {
    }

    MapLamps Find() {
        ReadCandidates();
        CountFullBright();
        MapLamps lamps;
        std::vector<Place> middles;
        std::size_t corners = 0;
        for (std::size_t index = 0; index < map.surfaces.size(); ++index) {
            LampSign sign = LampSign::Marked;
            const std::size_t more = std::min(map.surfaces[index].corners, kMostLampCorners);
            if (lamps.surfaces.size() < kMostSurfaceLamps && more <= kMostDrawnCorners - corners &&
                IsLamp(index, sign)) {
                const Place middle = MiddleOf(index);
                if (HasRoom(map.surfaces[index].normal, middle, lamps.surfaces, middles)) {
                    corners += more;
                    lamps.surfaces.push_back({index, sign, CornersOf(index)});
                    middles.push_back(middle);
                }
            }
        }
        for (const GlowSprite& glow : entities.glows) {
            const bool hasLamp = std::any_of(middles.begin(), middles.end(), [&glow](const Place& middle) {
                return DistanceTo({middle, middle}, glow.place) <= kLampReach;
            });
            const float behind = hasLamp ? 0.0f : BrightnessBehind(glow.place);
            if (!hasLamp && glow.brightness + behind >= kLowestGlow && lamps.sprites.size() < kMostSpriteLamps &&
                kDiscCorners <= kMostDrawnCorners - corners) {
                corners += kDiscCorners;
                lamps.sprites.push_back({glow.place, behind});
            }
        }
        return lamps;
    }

private:
    struct TextureUse {
        std::size_t lit = 0;
        std::size_t fullBright = 0;
    };

    static std::size_t CountModels(const MapCopy& map) {
        int last = 0;
        for (const MapSurface& surface : map.surfaces) {
            last = std::max(last, surface.model);
        }
        return static_cast<std::size_t>(last) + 1;
    }

    static bool HidesWhatIsBehind(const ModelUse& use) {
        return use.mode == kNormal || use.mode == kAlpha;
    }

    const ModelUse& UseOf(const MapSurface& surface) const {
        return entities.models[static_cast<std::size_t>(surface.model)];
    }

    void ReadCandidates() {
        candidates.resize(map.surfaces.size());
        std::vector<bool> canBeLamp(map.textures.size());
        for (std::size_t index = 0; index < map.textures.size(); ++index) {
            canBeLamp[index] = !StartsWith(LowerCase(map.textures[index].name), {"sky", "aaatrigger", "!"});
        }
        for (std::size_t index = 0; index < map.surfaces.size(); ++index) {
            const MapSurface& surface = map.surfaces[index];
            const ModelUse& use = UseOf(surface);
            if (surface.texture == kNoTexture || !canBeLamp[static_cast<std::size_t>(surface.texture)] ||
                !use.isDrawn || surface.corners == 0) {
                continue;
            }
            Candidate& candidate = candidates[index];
            candidate.isDrawn = MeasureBox(surface, use.origin, candidate.box);
            const float top = map.textures[static_cast<std::size_t>(surface.texture)].look.top / kWhite;
            if (use.mode == kTexture) {
                candidate.brightness = top * use.amount / kWhite;
            } else if (HidesWhatIsBehind(use) && surface.light.known) {
                candidate.brightness = top * surface.light.median / kWhite;
            }
        }
    }

    bool MeasureBox(const MapSurface& surface, const Place& origin, Box& box) const {
        for (std::size_t corner = 0; corner < surface.corners; ++corner) {
            Place place = map.corners[surface.firstCorner + corner];
            for (std::size_t axis = 0; axis < place.size(); ++axis) {
                place[axis] += origin[axis];
                box.lowest[axis] = corner == 0 ? place[axis] : std::min(box.lowest[axis], place[axis]);
                box.highest[axis] = corner == 0 ? place[axis] : std::max(box.highest[axis], place[axis]);
            }
            if (!IsSound(place)) {
                return false;
            }
        }
        return true;
    }

    // A wall in the sun is as bright as a lamp, so only the surfaces that face away from the sun tell which textures
    // light themselves.
    void CountFullBright() {
        uses.resize(map.textures.size());
        for (std::size_t index = 0; index < map.surfaces.size(); ++index) {
            const MapSurface& surface = map.surfaces[index];
            if (!candidates[index].isDrawn || !surface.light.known || !HidesWhatIsBehind(UseOf(surface))) {
                continue;
            }
            const float towardSun = std::inner_product(surface.normal.begin(), surface.normal.end(),
                entities.toSun.begin(), 0.0f);
            if (entities.hasSun && towardSun > 0.0f) {
                continue;
            }
            TextureUse& use = uses[static_cast<std::size_t>(surface.texture)];
            ++use.lit;
            use.fullBright += surface.light.dark >= kFullLight ? 1 : 0;
        }
    }

    bool IsLamp(std::size_t index, LampSign& sign) const {
        const MapSurface& surface = map.surfaces[index];
        const Candidate& candidate = candidates[index];
        if (!candidate.isDrawn || surface.corners > kMostSurfaceCorners) {
            return false;
        }
        const MapTexture& texture = map.textures[static_cast<std::size_t>(surface.texture)];
        const ModelUse& use = UseOf(surface);
        const bool isSmall = SizeOf(candidate.box) <= kLargestFixture;
        if (!IsBright(texture.look)) {
            return false;
        }
        if (use.mode == kTexture) {
            sign = LampSign::SeeThrough;
            return isSmall && use.amount >= kLowestSeeThroughAmount && texture.look.mean >= kBrightSeeThrough;
        }
        if (!HidesWhatIsBehind(use) || !surface.light.known || surface.light.median < kLitLamp) {
            return false;
        }
        const TextureUse& textureUse = uses[static_cast<std::size_t>(surface.texture)];
        if (IsMarked(texture.name)) {
            sign = LampSign::Marked;
        } else if (textureUse.fullBright * 2 > textureUse.lit) {
            sign = LampSign::FullBright;
        } else if (isSmall && HasPart(LowerCase(texture.name), {"light", "lite", "lamp", "lantern"})) {
            sign = LampSign::Named;
        } else if (isSmall && texture.look.mean >= kBrightLampGlass && HasGlow(candidate.box)) {
            sign = LampSign::BesideGlow;
        } else {
            return false;
        }
        return true;
    }

    // The mark can follow those of an animation, such as "+0~".
    static bool IsMarked(const std::string& name) {
        constexpr std::size_t kMarks = 4;
        return name.substr(0, kMarks).find('~') != std::string::npos;
    }

    bool HasGlow(const Box& box) const {
        return std::any_of(entities.glows.begin(), entities.glows.end(), [&box](const GlowSprite& glow) {
            return DistanceTo(box, glow.place) <= kGlowReach;
        });
    }

    // middles are those of the lamps.
    bool HasRoom(const Place& normal, const Place& middle, const std::vector<SurfaceLamp>& lamps,
        const std::vector<Place>& middles) const {
        std::size_t nearby = 0;
        for (std::size_t lamp = 0; lamp < lamps.size() && nearby < kMostLampsNearby; ++lamp) {
            const Place& other = map.surfaces[lamps[lamp].surface].normal;
            const float cosine = std::inner_product(normal.begin(), normal.end(), other.begin(), 0.0f);
            // Written so that a value that is not a number counts.
            const bool isElsewhere = DistanceTo({middle, middle}, middles[lamp]) > kLampNeighborhood ||
                cosine < kSameSide;
            nearby += isElsewhere ? 0 : 1;
        }
        return nearby < kMostLampsNearby;
    }

    // Leaves out one corner after the other, each time the one whose loss takes the least from the area.
    std::vector<std::size_t> CornersOf(std::size_t index) const {
        const MapSurface& surface = map.surfaces[index];
        std::vector<std::size_t> corners(surface.corners);
        std::iota(corners.begin(), corners.end(), std::size_t{0});
        const auto placeOf = [&](std::size_t number) {
            return map.corners[surface.firstCorner + corners[number % corners.size()]];
        };
        while (corners.size() > kMostLampCorners) {
            std::size_t least = 0;
            float leastArea = std::numeric_limits<float>::infinity();
            for (std::size_t number = 0; number < corners.size(); ++number) {
                const float area = AreaBetween(placeOf(number + corners.size() - 1), placeOf(number),
                    placeOf(number + 1));
                if (area < leastArea) {
                    leastArea = area;
                    least = number;
                }
            }
            corners.erase(corners.begin() + static_cast<std::ptrdiff_t>(least));
        }
        return corners;
    }

    Place MiddleOf(std::size_t index) const {
        const MapSurface& surface = map.surfaces[index];
        Place middle = UseOf(surface).origin;
        for (std::size_t corner = 0; corner < surface.corners; ++corner) {
            for (std::size_t axis = 0; axis < middle.size(); ++axis) {
                middle[axis] += map.corners[surface.firstCorner + corner][axis] / static_cast<float>(surface.corners);
            }
        }
        return middle;
    }

    float BrightnessBehind(const Place& place) const {
        float brightness = 0.0f;
        for (const Candidate& candidate : candidates) {
            if (candidate.isDrawn && candidate.brightness > brightness &&
                DistanceTo(candidate.box, place) <= kGlowReach) {
                brightness = candidate.brightness;
            }
        }
        return std::min(brightness, 1.0f);
    }

    const MapCopy& map;
    const Entities entities;
    std::vector<Candidate> candidates; // For each surface.
    std::vector<TextureUse> uses;      // For each texture.
};

} // namespace

TextureLook LookOf(const std::uint8_t* texels, std::size_t count, const std::uint8_t* palette, bool hasHoles) {
    TextureLook look;
    if (count == 0) {
        return look;
    }
    std::array<std::size_t, kPaletteColors> uses{};
    for (std::size_t texel = 0; texel < count; ++texel) {
        ++uses[texels[texel]];
    }
    // For a value that each color of the palette has: the one that only a twentieth of the texels exceeds.
    const auto valueAtTop = [count, &uses](const std::array<float, kPaletteColors>& values) {
        std::array<std::size_t, kPaletteColors> order{};
        std::iota(order.begin(), order.end(), std::size_t{0});
        std::sort(order.begin(), order.end(), [&values](std::size_t first, std::size_t second) {
            return values[first] < values[second];
        });
        const auto rank = static_cast<std::size_t>(kTopShare * static_cast<double>(count - 1));
        std::size_t passed = 0;
        for (const std::size_t color : order) {
            passed += uses[color];
            if (passed > rank) {
                return values[color];
            }
        }
        return 0.0f;
    };
    std::array<std::array<float, kPaletteColors>, kColors> channels{};
    std::array<float, kPaletteColors> brightness{};
    double sum = 0.0;
    for (std::size_t color = 0; color < kPaletteColors; ++color) {
        const bool isHole = hasHoles && color == kPaletteColors - 1;
        for (std::size_t channel = 0; channel < kColors; ++channel) {
            channels[channel][color] = isHole ? 0.0f : static_cast<float>(palette[color * kColors + channel]);
        }
        brightness[color] = BrightnessOf(channels[0][color], channels[1][color], channels[2][color]);
        sum += static_cast<double>(brightness[color]) * static_cast<double>(uses[color]);
    }
    look.top = valueAtTop(brightness);
    for (std::size_t channel = 0; channel < kColors; ++channel) {
        look.topColor[channel] = valueAtTop(channels[channel]);
    }
    look.mean = static_cast<float>(sum / static_cast<double>(count));
    return look;
}

bool IsBright(const TextureLook& look) {
    return look.top >= kBrightTexture;
}

LightLook LightOf(const std::uint8_t* samples, std::size_t places, std::size_t styles) {
    LightLook look;
    if (samples == nullptr || places == 0 || styles == 0) {
        return look;
    }
    std::vector<float> brightness(places);
    for (std::size_t place = 0; place < places; ++place) {
        std::array<float, kColors> light{};
        for (std::size_t style = 0; style < styles; ++style) {
            for (std::size_t channel = 0; channel < kColors; ++channel) {
                light[channel] += samples[(style * places + place) * kColors + channel];
            }
        }
        brightness[place] = BrightnessOf(std::min(light[0], kWhite), std::min(light[1], kWhite),
            std::min(light[2], kWhite));
    }
    const auto valueAt = [places, &brightness](double share) {
        const auto rank = static_cast<std::ptrdiff_t>(share * static_cast<double>(places - 1));
        std::nth_element(brightness.begin(), brightness.begin() + rank, brightness.end());
        return brightness[static_cast<std::size_t>(rank)];
    };
    look.known = true;
    look.dark = valueAt(kDarkShare);
    look.median = valueAt(kMiddleShare);
    return look;
}

MapLamps FindLamps(const MapCopy& map) {
    return LampFinder(map).Find();
}

} // namespace bloom
} // namespace cse
