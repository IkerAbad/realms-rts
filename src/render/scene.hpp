#pragma once

// Translation of what has to be drawn (map, markers, selection) into a batch of
// sprites. No SDL or GPU: it is tested by counting and checking instances.

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "render/atlas.hpp"
#include "render/projection.hpp"
#include "render/sprite_batch.hpp"
#include "render/view_params.hpp"
#include "sim/tile_map.hpp"

namespace realms::render {

struct Marker {
    Vec2 screen_pos;  // centre (without art) or feet (with art), screen pixels
    bool selected = false;
    Rgba color{};     // color propio (tipo de unidad); seleccionado usa marker_selected_color
    Rgba owner{};     // thin ring in the player's colour (with art: their cloth); alpha 0 = nothing
    Rgba badge{};     // small dot above (e.g. what a villager carries); alpha 0 = nothing
    std::int32_t health_permille = -1;  // health bar above; -1 = no bar
    bool hero = false;                  // hero ring
    // Art (F1): unit type whose figure is drawn (-1: flat disc), pose and facing.
    std::int32_t unit_type = -1;
    Pose pose = Pose::Idle;
    bool mirror = false;               // mira a la izquierda
    Rgba tint{255, 255, 255, 255};     // multiplica la figura (penumbra, recuerdo)
};

// Static object on the ground (building or resource node): a diamond the size of its
// footprint and another, smaller one inside, with the colour of the type.
struct SceneObject {
    sim::TileCoord origin;
    std::int32_t size = 1;
    Rgba base{};                      // diamond of the whole footprint; alpha 0 = none
    Rgba body{};                      // rombo interior
    std::int32_t body_percent = 100;  // side of the inner diamond relative to the footprint
    bool highlighted = false;         // selected: covered with hover_tile_color
    std::int32_t health_permille = -1;  // health bar over the centre; -1 = no bar
    // Art (F1). With art_type >= 0 the sprite of the building or resource is drawn instead
    // of the diamonds; base and body are ignored.
    enum class Art : std::uint8_t { None, Building, Node };
    Art art = Art::None;
    std::int32_t art_type = -1;
    std::int32_t variant = 0;               // recursos: variante del dibujo
    Rgba team{};                            // owner's colour for banners and canvas
    Rgba tint{255, 255, 255, 255};          // penumbra, recuerdo, ruina
    std::int32_t build_permille = 1000;     // under construction: the lower part shows
    std::int32_t fire_permille = 0;         // llamas y humo
};

// Tinted tile for debug overlays (sectors, flow field).
struct TileTint {
    sim::TileCoord tile;
    Rgba color;
};

struct Rect {
    Vec2 min;
    Vec2 max;
};

struct Scene {
    const sim::TileMap* map = nullptr;
    Camera camera;
    Vec2 screen;
    std::span<const SceneObject> objects;  // in painting order, under the markers
    std::span<const Marker> markers;       // in painting order
    std::optional<Rect> drag_rect;
    std::optional<sim::TileCoord> hovered_tile;
    std::span<const TileTint> tile_tints;  // drawn on the terrain, under the markers
    std::span<const Vec2> path_points;     // waypoints on screen
    std::span<const Vec2> projectiles;     // projectiles in flight, on screen
    // Fog of war of the watching player (sim::Fog per tile); empty = no fog.
    std::span<const std::uint8_t> fog;
    // Presentation clock (seconds) for flames and smoke: it does not come from the simulation.
    float time_s = 0.0f;
};

struct SceneStats {
    std::int32_t tiles_drawn = 0;
    std::int32_t objects_drawn = 0;
    std::int32_t markers_drawn = 0;
};

class SceneBuilder {
public:
    // terrain_colors[id] is the provisional RGB colour of terrain id.
    SceneBuilder(const ViewParams& view, const Atlas& atlas, std::vector<std::array<std::uint8_t, 3>> terrain_colors);

    SceneStats build(const Scene& scene, SpriteBatch& out);

    // Final colour of a tile (terrain + shading). Public for the tests.
    [[nodiscard]] Rgba tile_color(const sim::TileMap& map, sim::TileCoord c);

private:
    struct Bar {
        Vec2 center_top;
        std::int32_t permille = 0;
    };

    void refresh_tile_colors(const sim::TileMap& map);
    void add_health_bar(Vec2 center_top, std::int32_t permille, SpriteBatch& out) const;
    void add_sprite(const Sprite& sprite, Vec2 at, Rgba color, bool mirror, SpriteBatch& out,
                    float visible_fraction = 1.0f) const;
    void draw_flat_object(const Scene& scene, const SceneObject& o, SpriteBatch& out);
    void draw_art_object(const Scene& scene, const SceneObject& o, SpriteBatch& out);
    void draw_fire(const Scene& scene, const SceneObject& o, Vec2 center, SpriteBatch& out) const;
    void draw_marker(const Marker& m, SpriteBatch& out);
    [[nodiscard]] bool is_flat(const SceneObject& o) const;

    ViewParams view_;
    const Atlas* atlas_;
    std::vector<Bar> bars_;
    struct Drawable {
        float depth = 0.0f;
        bool marker = false;
        std::size_t index = 0;
    };
    std::vector<Drawable> drawables_;
    IsoProjection proj_;
    AtlasRegion diamond_;
    AtlasRegion disc_;
    AtlasRegion ring_;
    AtlasRegion solid_;
    std::vector<std::array<std::uint8_t, 3>> terrain_colors_;

    // Colours per tile, recomputed only when the map changes (pointer or revision).
    std::vector<Rgba> tile_colors_;
    const sim::TileMap* cached_map_ = nullptr;
    std::uint32_t cached_revision_ = 0;
};

}  // namespace realms::render
