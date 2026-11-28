#pragma once

// Minimap: what is drawn on it, without ImGui or GPU (it is tested). It respects the fog of the
// watching player: their units and buildings always; of the enemy, only what they see
// now and the buildings they remember; the resources, in what is explored.

#include <cstdint>
#include <optional>
#include <vector>

#include "render/view_params.hpp"
#include "sim/world.hpp"

namespace realms::game {

struct MinimapDot {
    sim::TileCoord origin;
    std::int32_t size = 1;  // tiles per side (buildings and resources)
    render::Rgba color{};
};

// player_colors[p]: colour of player p; resource_colors[r]: of resource r.
// viewer empty: everything is seen (replays).
[[nodiscard]] std::vector<MinimapDot> minimap_dots(const sim::Snapshot& snap, std::optional<sim::PlayerId> viewer,
                                                   const std::vector<render::Rgba>& player_colors,
                                                   const std::vector<render::Rgba>& node_colors);

}  // namespace realms::game
