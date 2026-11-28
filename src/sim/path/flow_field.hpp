#pragma once

// Flow field: accumulated cost from each tile to the destination, computed with a
// single Dijkstra starting from the destination. It serves a whole group with one search:
// each unit goes down the gradient from its tile.
//
// The Dijkstra is limited to a corridor of sectors (those of the abstract path and those
// the units occupy), not the whole map: O(corridor tiles).

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "sim/path/grid.hpp"

namespace realms::sim {

class FlowField {
public:
    FlowField(const PassGrid& grid, TileCoord goal, const SectorMask& corridor, GridSearch& search);

    [[nodiscard]] TileCoord goal() const noexcept { return goal_; }

    // Cost to the destination; kUnreached if the tile was left outside the corridor.
    [[nodiscard]] std::int32_t cost(const PassGrid& grid, TileCoord c) const noexcept;

    // Neighbour through which the cheapest path continues (step + cost from it). nullopt
    // at the destination or outside the field.
    [[nodiscard]] std::optional<TileCoord> next_step(const PassGrid& grid, TileCoord from) const noexcept;

    [[nodiscard]] std::size_t tiles_reached() const noexcept { return reached_; }

private:
    TileCoord goal_;
    std::vector<std::int32_t> cost_;
    std::size_t reached_ = 0;
};

}  // namespace realms::sim
