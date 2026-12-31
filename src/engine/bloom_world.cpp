#include "bloom_world.h"
#include "quakedef.h"
#include "gl_model.h"
#include "glquake.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace cse {
namespace bloom {
namespace {

std::unordered_map<const texture_s*, TextureLook> looks;

LightLook LightOfSurface(const msurface_s& surface) {
    constexpr int kLuxelShift = 4; // A place of the lightmap for every 16 units.
    constexpr byte kNoStyle = 255;
    static_assert(sizeof(color24) == 3 && std::is_trivially_copyable<color24>::value, "three bytes for each place");
    if (!surface.samples || surface.extents[0] < 0 || surface.extents[1] < 0) {
        return {};
    }
    const std::size_t places = static_cast<std::size_t>((surface.extents[0] >> kLuxelShift) + 1) *
        static_cast<std::size_t>((surface.extents[1] >> kLuxelShift) + 1);
    const auto styles = std::find(std::begin(surface.styles), std::end(surface.styles), kNoStyle);
    return LightOf(reinterpret_cast<const std::uint8_t*>(surface.samples), places,
        static_cast<std::size_t>(styles - std::begin(surface.styles)));
}

void AddTextures(const model_s& world, std::unordered_map<const texture_s*, int>& numbers, MapCopy& map) {
    for (int index = 0; index < world.numtextures; ++index) {
        const texture_s* texture = world.textures[index];
        MapTexture copy;
        if (texture) {
            const char* end = std::find(std::begin(texture->name), std::end(texture->name), '\0');
            copy = {std::string(texture->name, end), LookOf(*texture)};
            numbers.insert({texture, index});
        }
        map.textures.push_back(std::move(copy));
    }
}

void AddSurface(const msurface_s& surface, const std::unordered_map<const texture_s*, int>& numbers, MapCopy& map) {
    MapSurface copy;
    copy.firstCorner = map.corners.size();
    const auto texture = surface.texinfo ? numbers.find(surface.texinfo->texture) : numbers.end();
    constexpr int kNoWall = SURF_DRAWSKY | SURF_DRAWTURB;
    if (texture != numbers.end() && (surface.flags & kNoWall) == 0 && surface.polys && surface.plane) {
        copy.texture = texture->second;
        copy.corners = static_cast<std::size_t>((std::max)(surface.polys->numverts, 0));
        for (std::size_t corner = 0; corner < copy.corners; ++corner) {
            // A polygon has more corners than the type says.
            const float* place = &surface.polys->verts[0][0] + corner * VERTEXSIZE;
            map.corners.push_back({place[0], place[1], place[2]});
        }
        const float side = (surface.flags & SURF_PLANEBACK) != 0 ? -1.0f : 1.0f;
        for (std::size_t axis = 0; axis < copy.normal.size(); ++axis) {
            copy.normal[axis] = surface.plane->normal[axis] * side;
        }
        copy.light = LightOfSurface(surface);
    }
    map.surfaces.push_back(copy);
}

} // namespace

void ForgetTextures() {
    looks.clear();
}

void RememberTexture(const texture_s& texture, const std::uint8_t* texels, const std::uint8_t* palette) {
    constexpr char kHoles = '{';
    looks[&texture] = LookOf(texels, static_cast<std::size_t>(texture.width) * texture.height, palette,
        texture.name[0] == kHoles);
}

TextureLook LookOf(const texture_s& texture) {
    const auto found = looks.find(&texture);
    return found == looks.end() ? TextureLook{} : found->second;
}

WorldLamps FindWorldLamps(const model_s& world) {
    MapCopy map;
    std::unordered_map<const texture_s*, int> numbers;
    AddTextures(world, numbers, map);
    for (int index = 0; index < world.numsurfaces; ++index) {
        AddSurface(world.surfaces[index], numbers, map);
    }
    for (int model = 0; model < world.numsubmodels; ++model) {
        const dmodel_t& part = world.submodels[model];
        for (int face = 0; face < part.numfaces; ++face) {
            map.surfaces[static_cast<std::size_t>(part.firstface + face)].model = model;
        }
    }
    if (world.entities) {
        map.entities = world.entities;
    }
    const MapLamps found = FindLamps(map);
    WorldLamps lamps;
    lamps.sprites = found.sprites;
    for (const SurfaceLamp& lamp : found.surfaces) {
        lamps.surfaces.push_back({&world.surfaces[lamp.surface], lamp.corners});
    }
    return lamps;
}

} // namespace bloom
} // namespace cse
