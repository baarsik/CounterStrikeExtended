#include "bloom_view.h"
#include "quakedef.h"
#include "client.h"
#include "cvar.h"
#include "gl_model.h"
#include "glquake.h"
#include "mathlib.h"
#include "render.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <utility>

extern byte texgammatable[256];
extern cl_entity_t* currententity;
extern cvar_t r_drawentities;
extern int r_framecount;

texture_t* R_TextureAnimation(msurface_t* surface);

namespace cse {
namespace bloom {
namespace {

using Color = std::array<float, 3>;
using SurfaceRange = std::pair<const msurface_s* const*, const msurface_s* const*>;

constexpr float kWhite = 255.0f;
constexpr int kMostAmount = 255;

bool IsMovedModel(const cl_entity_t& entity) {
    return entity.origin[0] != 0.0f || entity.origin[1] != 0.0f || entity.origin[2] != 0.0f ||
        entity.angles[0] != 0.0f || entity.angles[1] != 0.0f || entity.angles[2] != 0.0f;
}

// Where an entity shows its model now.
class Placement {
public:
    Placement() = default;

    explicit Placement(const cl_entity_t& entity) : moves(IsMovedModel(entity)) {
        vec3_t angles;
        R_PlaceEntity(entity.origin, entity, place, angles);
        AngleMatrix(angles, axes);
    }

    Place Of(const float* corner) const {
        if (!moves) {
            return {corner[0], corner[1], corner[2]};
        }
        Place moved;
        for (std::size_t axis = 0; axis < moved.size(); ++axis) {
            moved[axis] = DotProduct(corner, axes[axis]) + place[axis];
        }
        return moved;
    }

private:
    bool moves = false;
    vec3_t place = {};
    float axes[3][4] = {};
};

class LampList {
public:
    explicit LampList(BloomLamps& list) : lamps(list) {
    }

    // Null as the most light: a lamp of the solid world.
    void Add(const msurface_s& surface, const Placement& placement, const Color* most) {
        const auto count = static_cast<std::size_t>((std::max)(surface.polys->numverts, 0));
        std::array<Place, kMostLampCorners> corners;
        if (count > corners.size() || !HasRoom(count)) {
            return;
        }
        for (std::size_t corner = 0; corner < count; ++corner) {
            corners[corner] = placement.Of(&surface.polys->verts[0][0] + corner * VERTEXSIZE);
        }
        if (most) {
            lamps.AddLatePolygon(corners.data(), count, *most);
        } else {
            lamps.AddPolygon(corners.data(), count);
        }
    }

    void AddSprite(const Place& place, const Color& most) {
        if (HasRoom(1)) {
            lamps.AddDisc(place, kSpriteLampRadius, most);
        }
    }

private:
    bool HasRoom(std::size_t corners) const {
        return lamps.lamps.size() < kMostLampsInView && lamps.corners.size() + corners <= kMostCornersInView;
    }

    BloomLamps& lamps;
};

SurfaceRange LampsOf(const model_t& model, const WorldLamps& world) {
    const msurface_s* const first = model.surfaces + model.firstmodelsurface;
    const msurface_s* const* const begin = world.surfaces.data();
    const msurface_s* const* const end = begin + world.surfaces.size();
    const std::less<const msurface_s*> before;
    return {std::lower_bound(begin, end, first, before),
        std::lower_bound(begin, end, first + model.nummodelsurfaces, before)};
}

// What the surface shows now of the textures that take turns, by time or by the switch of its entity.
TextureLook LookNow(const msurface_s& surface, cl_entity_t& entity) {
    cl_entity_t* const drawn = std::exchange(currententity, &entity);
    const TextureLook look = LookOf(*R_TextureAnimation(const_cast<msurface_t*>(&surface)));
    currententity = drawn;
    return look;
}

void AddWorldSurfaces(const WorldLamps& world, LampList& list) {
    // The world shows the first texture of a switch.
    static cl_entity_t worldEntity = {};
    const SurfaceRange range = LampsOf(*cl.worldmodel, world);
    for (auto lamp = range.first; lamp != range.second; ++lamp) {
        if ((*lamp)->visframe == r_framecount && IsBright(LookNow(**lamp, worldEntity))) {
            list.Add(**lamp, Placement(), nullptr);
        }
    }
}

// What a lamp gives at most that is drawn after the solid world: its own color, and what is seen through it.
Color MostOf(const TextureLook& look, float strength) {
    Color most;
    for (std::size_t channel = 0; channel < most.size(); ++channel) {
        const float own = texgammatable[static_cast<std::uint8_t>(look.topColor[channel])] / kWhite;
        most[channel] = own * strength + (1.0f - strength);
    }
    return most;
}

void AddBrushEntity(const WorldLamps& world, cl_entity_t& entity, LampList& list) {
    const int mode = entity.curstate.rendermode;
    const int amount = (std::min)(entity.curstate.renderamt, kMostAmount);
    const bool isSolid = mode == kRenderNormal;
    const bool isSeeThrough = mode == kRenderTransTexture && amount >= kLowestSeeThroughAmount;
    if (entity.model->surfaces != cl.worldmodel->surfaces || (!isSolid && !isSeeThrough && mode != kRenderTransAlpha)) {
        return;
    }
    const SurfaceRange range = LampsOf(*entity.model, world);
    if (range.first == range.second) {
        return;
    }
    const Placement placement(entity);
    const float strength = isSeeThrough ? static_cast<float>(amount) / kMostAmount : 1.0f;
    for (auto lamp = range.first; lamp != range.second; ++lamp) {
        const TextureLook look = LookNow(**lamp, entity);
        if (IsBright(look)) {
            const Color most = MostOf(look, strength);
            list.Add(**lamp, placement, isSolid ? nullptr : &most);
        }
    }
}

void AddSprite(const WorldLamps& world, const cl_entity_t& entity, LampList& list) {
    // The map file and the messages of a server round places.
    constexpr float kSamePlace = 1.0f;
    const int mode = entity.curstate.rendermode;
    if (mode != kRenderGlow && mode != kRenderTransAdd) {
        return;
    }
    const auto isHere = [&entity](const SpriteLamp& sprite) {
        return std::fabs(sprite.place[0] - entity.origin[0]) <= kSamePlace &&
            std::fabs(sprite.place[1] - entity.origin[1]) <= kSamePlace &&
            std::fabs(sprite.place[2] - entity.origin[2]) <= kSamePlace;
    };
    const auto sprite = std::find_if(world.sprites.begin(), world.sprites.end(), isHere);
    if (sprite == world.sprites.end()) {
        return;
    }
    const color24& color = entity.curstate.rendercolor;
    // The game draws a sprite without a color in white.
    const bool isWhite = color.r == 0 && color.g == 0 && color.b == 0;
    const Color own = isWhite ? Color{kWhite, kWhite, kWhite} :
        Color{static_cast<float>(color.r), static_cast<float>(color.g), static_cast<float>(color.b)};
    const float strength = static_cast<float>((std::clamp)(entity.curstate.renderamt, 0, kMostAmount)) / kMostAmount;
    Color most;
    for (std::size_t channel = 0; channel < most.size(); ++channel) {
        most[channel] = (std::min)(own[channel] / kWhite * strength + sprite->behind, 1.0f);
    }
    list.AddSprite(sprite->place, most);
}

} // namespace

void AddVisibleLamps(const WorldLamps& world, BloomLamps& lamps) {
    LampList list(lamps);
    AddWorldSurfaces(world, list);
    if (r_drawentities.value == 0.0f) {
        return;
    }
    for (int index = 0; index < cl_numvisedicts; ++index) {
        cl_entity_t& entity = *cl_visedicts[index];
        if (entity.model->type == mod_brush) {
            AddBrushEntity(world, entity, list);
        } else if (entity.model->type == mod_sprite) {
            AddSprite(world, entity, list);
        }
    }
}

} // namespace bloom
} // namespace cse
