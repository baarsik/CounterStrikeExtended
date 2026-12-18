#include "BackdropLayer.h"

#include <algorithm>
#include <cmath>
#include <span>

#include "main.h"

#include "hud/radar/integration/Performance.h"

#include "NativeSdk.h"
#include <ncl_math/aabb.h>
#include <ncl_math/clip.h>
#include <ncl_math/color.h>
#include "radar_cvars.h"
#include "hud_glass.h"

#include "hud/radar/integration/RadarConfig.h"
#include "hud/radar/render/RadarDraw.h"
#include "hud/radar/markers/RadarLayerMarker.h"
#include "hud/radar/policy/SmokeRegistry.h"

namespace {
constexpr cvars::CvarDefinition kOpacityCvar = radar::FindCvar("hud_radar_opacity");
static_assert(kOpacityCvar.name);

constexpr float kColorByteMaximum = 255.0f;

// Matches SmokeRegistry's own table size: the registry never reports more.
constexpr int kMaxSmokeDiscs = 16;

float ComputeOpacityFraction() {
    return std::clamp(g_RadarCfg.opacity->value, kOpacityCvar.min_value, kOpacityCvar.max_value) /
           kOpacityCvar.max_value;
}

// out holds up to 8 vertices.
int ClipTileToBox(std::span<const ncl_math::UvVertex, 4> quad, const RadarBox& box, std::span<ncl_math::UvVertex> out) {
    ncl_math::UvVertex a[10], b[10];
    int n = ncl_math::ClipHalfPlane(quad, 0, box.x, true, a);
    n = ncl_math::ClipHalfPlane({a, (size_t)n}, 0, box.x + box.size, false, b);
    n = ncl_math::ClipHalfPlane({b, (size_t)n}, 1, box.y, true, a);
    n = ncl_math::ClipHalfPlane({a, (size_t)n}, 1, box.y + box.size, false, out);
    return n;
}
} // namespace

BackdropLayer::BackdropLayer(RadarDrawContext& draw, radar::integration::Performance& performance, SmokeRegistry& smoke)
    : smoke_(smoke), overview_(performance), draw_(draw), performance_(performance) {}

RadarMapStatus BackdropLayer::EnsureMap(RadarMapMode mode, const RadarMapLayers* layers, bool prepare_only) {
    return overview_.EnsureLoaded(mode, layers, prepare_only);
}

RadarMapStatus BackdropLayer::EnsureLayerImage(const RadarMapLayers& layers, int layer, uint64_t frame) {
    return overview_.EnsureLayerImage(layers, layer, frame);
}

RadarMapStatus BackdropLayer::EnsureTopMap(RadarMapMode mode, bool prepare_only, const RadarMapLayers* layers) {
    return overview_.EnsureTopImage(mode, prepare_only, layers);
}

void BackdropLayer::ResetLayerImages() {
    overview_.ResetLayerImages();
}

void BackdropLayer::OnVidInit(bool release) {
    overview_.Invalidate(release);
    clamped_sprite_ = nullptr; // sprite textures come back with default wrap
}

void BackdropLayer::Draw(const RadarFrame& frame) {
    performance::PerformanceCpuScope scope(performance_.get_monitor(), performance::PerfStage::RadarBackdrop);
    DrawBackground(frame);

    // Commit the queued background disc before the map: the no-shader tile path draws through
    // the engine TriAPI, which never triggers the batch flush, so the disc would land on top.
    draw_.FlushPrims();

    {
        performance::PerformanceGpuScope gpu(performance_.get_monitor(), performance::PerfStage::RadarMapDraw);

        if (overview_.is_runtime()) {
            DrawRuntimeMap(frame);
        } else {
            DrawOverviewTiles(frame);
        }
    }

    if (!frame.ctx.spectating) {
        DrawSmoke(frame);
    }
    DrawBorder(frame);
}

void BackdropLayer::DrawBackground(const RadarFrame& frame) {
    float opacity = ComputeOpacityFraction();
    int a = (int)(opacity * kColorByteMaximum);

    if (a <= 0) {
        return;
    }

    const RadarBox& box = frame.box;
    bool round = frame.shape.round;
    ncl_math::Color fill{0, 0, 0, a};

    // Smoked Tactical Glass puts the radar on the same glass as the other panels; Original keeps it black.
    draw_.FlushPrims();
    const cse::ui::BackdropRect rect{(int)std::lround(box.x), (int)std::lround(box.y), (int)std::lround(box.size),
        (int)std::lround(box.size)};
    if (DrawHudGlassBackdrop(rect, round ? box.size * 0.5f : 0.0f, opacity)) {
        const cse::ui::Rgba glaze = HudGlassGlaze();
        // A flashbang washes the whole backdrop, as it did the black one, so the glaze thickens with the fade.
        const float glaze_alpha = glaze.a + (kColorByteMaximum - glaze.a) * draw_.get_fade_amount();
        fill = {glaze.r, glaze.g, glaze.b, (int)(glaze_alpha * opacity)};
    }

    if (round) {
        draw_.DrawDisc(frame.shape.center, frame.shape.radius, fill);
    } else {
        ncl_math::Color c = draw_.ApplyFade(fill);
        gEngfuncs.pfnFillRGBABlend(rect.x, rect.y, rect.width, rect.height, c.r, c.g, c.b, fill.a);
    }
}

void BackdropLayer::DrawRuntimeMap(const RadarFrame& frame) {
    const RuntimeMap& runtime_map = overview_.get_runtime_map();
    ncl_math::Vector2 c0 = frame.t.WorldToScreen({runtime_map.bounds.min.x, runtime_map.bounds.min.y});
    ncl_math::Vector2 c1 = frame.t.WorldToScreen({runtime_map.bounds.max.x, runtime_map.bounds.min.y});
    ncl_math::Vector2 c2 = frame.t.WorldToScreen({runtime_map.bounds.max.x, runtime_map.bounds.max.y});
    ncl_math::Vector2 c3 = frame.t.WorldToScreen({runtime_map.bounds.min.x, runtime_map.bounds.max.y});

    float xy[8] = {c0.x, c0.y, c1.x, c1.y, c2.x, c2.y, c3.x, c3.y};
    const float uv[8] = {0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};

    float opacity = ComputeOpacityFraction();

    if (NativeRadar_Renderer()) {
        draw_.DrawMapTexture(runtime_map.service_texture, xy, uv, {1.0f, 1.0f, 1.0f, opacity}, frame.shape.center,
            frame.shape.radius, !frame.shape.round, g_RadarCfg.map_smoothing->value != 0.0f);
        return;
    }

    draw_.DrawMapTexture(runtime_map.texture, xy, uv, {1.0f, 1.0f, 1.0f, opacity}, frame.shape.center,
                         frame.shape.radius, !frame.shape.round, g_RadarCfg.map_smoothing->value != 0.0f);
}

void BackdropLayer::EnsureSpriteClamped(model_t* map, int total_frames) {
    if (map == clamped_sprite_) {
        return;
    }

    // GL_LINEAR samples past the tile edges and leaves transparent seams between tiles.
    triangleapi_t* tri = gEngfuncs.pTriAPI;

    for (int i = 0; i < total_frames; i++) {
        tri->SpriteTexture(map, i);
        draw_.ClampBoundTexture();
    }

    clamped_sprite_ = map;
}

void BackdropLayer::DrawOverviewTile(const RadarBox& box, const TileCorners& corners, bool masked) {
    triangleapi_t* tri = gEngfuncs.pTriAPI;

    if (masked) {
        // The mask shader discards outside the box; clipping here would cut its feathered rim.
        tri->Begin(TRI_QUADS);
        tri->TexCoord2f(0, 0);
        tri->Vertex3f(corners.base.x, corners.base.y, 0.0f);
        tri->TexCoord2f(0, 1);
        tri->Vertex3f(corners.right.x, corners.right.y, 0.0f);
        tri->TexCoord2f(1, 1);
        tri->Vertex3f(corners.far_corner.x, corners.far_corner.y, 0.0f);
        tri->TexCoord2f(1, 0);
        tri->Vertex3f(corners.up.x, corners.up.y, 0.0f);
        tri->End();
        return;
    }

    const ncl_math::UvVertex quad[4] = {
        {corners.base, {0.0f, 0.0f}},
        {corners.right, {0.0f, 1.0f}},
        {corners.far_corner, {1.0f, 1.0f}},
        {corners.up, {1.0f, 0.0f}},
    };
    ncl_math::UvVertex clipped[10];
    int cn = ClipTileToBox(quad, box, clipped);

    if (cn < 3) {
        return;
    }

    tri->Begin(TRI_TRIANGLE_FAN);

    for (int i = 0; i < cn; i++) {
        tri->TexCoord2f(clipped[i].uv.x, clipped[i].uv.y);
        tri->Vertex3f(clipped[i].pos.x, clipped[i].pos.y, 0.0f);
    }

    tri->End();
}

void BackdropLayer::DrawOverviewTiles(const RadarFrame& frame) {
    model_t* map = overview_.get_sprite();

    if (!map) {
        return;
    }

    const RadarBox& box = frame.box;
    const RadarTransform& transform = frame.t;
    float opacity = ComputeOpacityFraction();

    triangleapi_t* tri = gEngfuncs.pTriAPI;
    tri->RenderMode(kRenderTransAlpha);
    tri->CullFace(TRI_NONE);
    tri->Color4f(1.0f, 1.0f, 1.0f, opacity);

    const auto* service = NativeRadar_Renderer();
    if (!service) {
        EnsureSpriteClamped(map, transform.total_frames);
    }

    bool masked = g_RadarCfg.map_mask->value != 0.0f &&
                  (service ? draw_.CheckMaskAvailable() :
                    draw_.BeginMask(frame.shape.center, frame.shape.radius, 1.5f, 0.0f, !frame.shape.round));

    ncl_math::Aabb2 box_rect = {{box.x, box.y}, {box.x + box.size, box.y + box.size}};
    ncl_math::Vector2 row = transform.tile_origin;
    int sprite_frame = 0;

    for (int ty = 0; ty < transform.y_tiles; ty++) {
        ncl_math::Vector2 base = row;

        for (int tx = 0; tx < transform.x_tiles; tx++) {
            if (sprite_frame >= transform.total_frames) {
                break;
            }

            TileCorners corners;
            corners.base = base;
            corners.right = base + transform.right;
            corners.up = base + transform.up;
            corners.far_corner = base + transform.right + transform.up;

            ncl_math::Aabb2 tile = ncl_math::Aabb2::Empty();
            tile.Include(corners.base);
            tile.Include(corners.right);
            tile.Include(corners.up);
            tile.Include(corners.far_corner);

            if (tile.Overlaps(box_rect)) {
                if (service) {
                    CseRadarMapTextureDraw draw{};
                    const auto result = service->ResolveSpriteTexture(NativeRadar_RendererState().rendererEpoch,
                        map, sprite_frame, &draw.texture);
                    if (result == CSE_RADAR_OK) {
                        draw.mode = masked ? CSE_RADAR_MAP_MASKED_OVERVIEW : CSE_RADAR_MAP_PLAIN_OVERVIEW;
                        draw.modulation[0] = 1;
                        draw.modulation[1] = 1;
                        draw.modulation[2] = 1;
                        constexpr float kAlphaByteScale = 255;
                        draw.modulation[3] = std::floor(opacity * kAlphaByteScale) / kAlphaByteScale;
                        const ncl_math::UvVertex quad[4] = {{corners.base, {0, 0}}, {corners.right, {0, 1}},
                            {corners.far_corner, {1, 1}}, {corners.up, {1, 0}}};
                        ncl_math::UvVertex clipped[CSE_RADAR_TEXTURED_POLYGON_CAPACITY];
                        const auto count = masked ? 4 : ClipTileToBox(quad, box, clipped);
                        const auto* vertices = masked ? quad : clipped;
                        draw.vertexCount = static_cast<std::uint32_t>(count);
                        if (masked) {
                            draw.mask = {{frame.shape.center.x, frame.shape.center.y}, frame.shape.radius, 1.5f,
                                static_cast<std::uint32_t>(frame.shape.round ?
                                    CSE_RADAR_SHAPE_CIRCLE : CSE_RADAR_SHAPE_SQUARE), 0};
                        }
                        for (int index = 0; index < count; ++index) {
                            draw.vertices[index] = {{vertices[index].pos.x, vertices[index].pos.y},
                                {vertices[index].uv.x, vertices[index].uv.y}};
                        }
                        if (count >= 3) {
                            draw_.DrawOverviewTexture(draw);
                        }
                    } else {
                        NativeRadar_ReportRenderResult("sprite", result);
                    }
                } else {
                    tri->SpriteTexture(map, sprite_frame);
                    DrawOverviewTile(box, corners, masked);
                }
            }

            sprite_frame++;
            base = base + transform.up;
        }

        row = row + transform.right;
    }

    if (masked && !service) {
        draw_.EndMask();
    }

    tri->RenderMode(kRenderNormal);
}

void BackdropLayer::DrawSmoke(const RadarFrame& frame) {
    SmokeRegistry::Disc smokes[kMaxSmokeDiscs];
    int n = smoke_.Collect(smokes, frame.time);

    if (n == 0) {
        return;
    }

    draw_.SetPrimClip(frame.shape.center, frame.shape.radius, !frame.shape.round);
    draw_.BeginPrims();

    for (int i = 0; i < n; i++) {
        ncl_math::Vector2 s = frame.t.WorldToScreen({smokes[i].center.x, smokes[i].center.y});
        ncl_math::Vector2 e = frame.t.WorldToScreen({smokes[i].center.x + smokes[i].radius, smokes[i].center.y});
        float sr = std::max(2.0f, (e - s).Length());
        RadarLayerStyle style = RadarLayerMarker_ComputeStyle(frame.layer_view, smokes[i].center);

        draw_.DrawDisc(s, sr, {210, 210, 210, (int)(110 * style.opacity)});

        RadarLayerPlacement placement = RadarLayerMarker_Place(frame.shape, s, 3, style);
        draw_.DrawLayerIndicator(placement.indicator, style.vertical, 3, {210, 210, 210, (int)(110 * style.opacity)});
    }

    draw_.EndPrims();
    draw_.ClearPrimClip();
}

void BackdropLayer::DrawBorder(const RadarFrame& frame) {
    ncl_math::Color rim{230, 220, 150};

    if (frame.ctx.highlight_team == RadarTeam::Terrorist) {
        rim = {235, 215, 95};
    } else if (frame.ctx.highlight_team == RadarTeam::CounterTerrorist) {
        rim = {120, 190, 255};
    }

    const uint8_t ca = 255;
    const int thickness = 1;

    if (frame.shape.round) {
        float outer = frame.shape.radius;
        float inner = outer - (float)thickness - 0.5f;
        draw_.DrawBorderRing(frame.shape.center, outer, inner, 1.0f, rim.WithAlpha(ca));
        return;
    }

    int x1 = (int)frame.box.x;
    int y1 = (int)frame.box.y;
    int w = (int)frame.box.size;

    ncl_math::Color f = draw_.ApplyFade(rim);
    gEngfuncs.pfnFillRGBABlend(x1, y1, w, thickness, f.r, f.g, f.b, ca);
    gEngfuncs.pfnFillRGBABlend(x1, y1 + w - thickness, w, thickness, f.r, f.g, f.b, ca);
    gEngfuncs.pfnFillRGBABlend(x1, y1, thickness, w, f.r, f.g, f.b, ca);
    gEngfuncs.pfnFillRGBABlend(x1 + w - thickness, y1, thickness, w, f.r, f.g, f.b, ca);
}
