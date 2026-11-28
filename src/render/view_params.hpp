#pragma once

#include <array>
#include <cstdint>

#include "sim/units.hpp"

namespace realms::render {

using Rgba = std::array<std::uint8_t, 4>;

// Parameters of the projection and of the provisional look. Integers: they come from
// data/config/engine.toml, which only accepts integers.
struct ViewParams {
    std::int32_t tile_width_px = 0;   // width of a tile's diamond
    std::int32_t tile_height_px = 0;  // height of the diamond; 2:1 => half the width
    std::int32_t marker_radius_px = 0;

    // Height shading: brightness of level 0 in % (the top level is 100 %) and
    // adjustment per level of difference with the tile behind (light from the north).
    std::int32_t elevation_shade_min_percent = 0;
    std::int32_t hillshade_step_percent = 0;

    Rgba clear_color{};
    Rgba debug_overlay_color{};  // debug overlays (portals, flow field)
    Rgba marker_selected_color{};
    Rgba selection_rect_color{};  // alpha < 255: translucent fill
    Rgba hover_tile_color{};

    // Static objects (M3): side of the inner diamond relative to the footprint, brightness of a
    // building under construction and colours of the placement ghost and of each resource.
    std::int32_t building_body_percent = 0;
    std::int32_t node_body_percent = 0;
    std::int32_t construction_shade_percent = 0;
    Rgba ghost_valid_color{};
    Rgba ghost_invalid_color{};
    std::array<Rgba, sim::kResourceCount> resource_colors{};  // by sim::Resource

    // Combat (M4): health bars, projectiles and hero ring.
    std::int32_t health_bar_width_px = 0;
    std::int32_t health_bar_height_px = 0;
    std::int32_t health_low_permille = 0;  // below this, the bar uses health_low_color
    Rgba health_back_color{};
    Rgba health_color{};
    Rgba health_low_color{};
    Rgba projectile_color{};
    Rgba hero_color{};
    Rgba fire_color{};                    // a burning building tends to this colour
    std::int32_t burned_shade_percent = 0;  // brightness of a burnt building

    // Fog of war: colour of the unexplored, brightness of the explored that is not seen
    // now (and of what is remembered) and the night veil (colour and opacity at full night).
    Rgba fog_unexplored_color{};
    std::int32_t fog_explored_shade_percent = 0;
    Rgba night_color{};

    // Minimap: width in pixels (height, half: it is a diamond like the view) and cells
    // per side in which the terrain is summarised.
    std::int32_t minimap_width_px = 0;
    std::int32_t minimap_cells = 1;

    // Art and animation (F1). Figures are picked and clicked above the feet.
    std::int32_t unit_pick_lift_px = 0;
    std::int32_t walk_frame_ms = 1;        // each step of the walk cycle
    std::int32_t work_frame_ms = 1;        // tool stroke when working
    std::int32_t attack_strike_ticks = 0;  // after striking, ticks with the weapon extended
    std::int32_t attack_windup_ticks = 0;  // before striking, ticks with the weapon raised
    std::int32_t flame_fps = 1;
    std::int32_t flames_per_tile = 0;      // at full intensity, per tile of side
    std::int32_t smoke_rise_px = 0;        // how far a puff rises before dissolving
    std::int32_t smoke_period_ms = 1;
    std::int32_t smoke_alpha_percent = 0;
    std::int32_t construction_min_percent = 0;  // visible height of a building just started
};

}  // namespace realms::render
