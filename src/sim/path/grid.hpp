#pragma once

// Passability grid and searches over it. Movement in 8 directions with
// integer octile cost (10 straight, 14 diagonal on flat ground) and no corner cutting: a
// diagonal is only valid if the two orthogonal tiles it brushes are also
// passable.
//
// Cost is time: each tile weighs what it takes to cross it (the inverse of its %
// of speed: forest, hills, ford, road). A step costs the base cost times the
// average of the weights of its two tiles, so it is symmetric and a Dijkstra from the
// destination gives the cost towards it (flow fields). The octile heuristic uses the lowest
// weight on the map: it never overestimates and is consistent.

#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <vector>

#include "sim/tile_map.hpp"

namespace realms::sim {

inline constexpr std::int32_t kStraightCost = 10;
inline constexpr std::int32_t kDiagonalCost = 14;
inline constexpr std::int32_t kUnreached = std::numeric_limits<std::int32_t>::max();
// Weight of a tile: thousandths of the time to cross a flat one (100 % speed).
inline constexpr std::int32_t kWeightUnit = 1000;
inline constexpr std::int32_t kSpeedFull = 100;

[[nodiscard]] constexpr std::int32_t tile_weight(std::int32_t speed_percent) noexcept {
    return (kWeightUnit * kSpeedFull + speed_percent / 2) / speed_percent;
}

// Cost of a step of base cost (10 or 14) between two tiles of weights wa and wb.
[[nodiscard]] constexpr std::int32_t weighted_step(std::int32_t base, std::int32_t wa, std::int32_t wb) noexcept {
    return (base * (wa + wb) + kWeightUnit) / (2 * kWeightUnit);
}

struct Direction {
    std::int32_t dx;
    std::int32_t dy;
    std::int32_t cost;
};

// Fixed order of neighbours: it is part of the determinism of all searches.
inline constexpr std::array<Direction, 8> kDirections{{
    {1, 0, kStraightCost},
    {0, 1, kStraightCost},
    {-1, 0, kStraightCost},
    {0, -1, kStraightCost},
    {1, 1, kDiagonalCost},
    {-1, 1, kDiagonalCost},
    {-1, -1, kDiagonalCost},
    {1, -1, kDiagonalCost},
}};

// Admissible and consistent octile heuristic for the 10/14 costs.
[[nodiscard]] constexpr std::int32_t octile_distance(TileCoord a, TileCoord b) noexcept {
    const std::int32_t dx = a.x > b.x ? a.x - b.x : b.x - a.x;
    const std::int32_t dy = a.y > b.y ? a.y - b.y : b.y - a.y;
    const std::int32_t lo = dx < dy ? dx : dy;
    const std::int32_t hi = dx < dy ? dy : dx;
    return kStraightCost * hi + (kDiagonalCost - kStraightCost) * lo;
}

// Passability = passable terrain with no static object on it (building, tree,
// mine). The blocking layer lives here and not in the TileMap: the terrain map does not change
// during the match and the snapshots share it without copying it.
class PassGrid {
public:
    // passable_by_terrain[id] says whether terrain id is passable; speed_percent_by_terrain,
    // its % of speed (empty: everything weighs like flat ground).
    PassGrid(const TileMap& map, std::span<const std::uint8_t> passable_by_terrain,
             std::span<const std::int32_t> speed_percent_by_terrain = {});

    [[nodiscard]] std::int32_t width() const noexcept { return width_; }
    [[nodiscard]] std::int32_t height() const noexcept { return height_; }
    [[nodiscard]] bool contains(TileCoord c) const noexcept {
        return c.x >= 0 && c.y >= 0 && c.x < width_ && c.y < height_;
    }
    [[nodiscard]] std::size_t index(TileCoord c) const noexcept {
        return static_cast<std::size_t>(c.y) * static_cast<std::size_t>(width_) + static_cast<std::size_t>(c.x);
    }
    [[nodiscard]] TileCoord coord(std::size_t i) const noexcept {
        return {static_cast<std::int32_t>(i % static_cast<std::size_t>(width_)),
                static_cast<std::int32_t>(i / static_cast<std::size_t>(width_))};
    }
    [[nodiscard]] bool passable(TileCoord c) const noexcept { return contains(c) && pass_[index(c)] != 0; }
    // Only the terrain, without objects: where something can be placed.
    [[nodiscard]] bool terrain_passable(TileCoord c) const noexcept {
        return contains(c) && terrain_pass_[index(c)] != 0;
    }
    [[nodiscard]] bool blocked(TileCoord c) const noexcept { return contains(c) && blocked_[index(c)] != 0; }

    // Marks or frees a tile occupied by a static object. The components are
    // out of date until relabel_components(): the changes of a tick are grouped.
    void set_blocked(TileCoord c, bool blocked) noexcept;
    void relabel_components() { label_components(); }

    // % of speed that prevails over the terrain's at c (road); 0 removes it. The
    // heuristic is out of date until refresh_heuristic().
    void set_speed_override(TileCoord c, std::int32_t speed_percent) noexcept;
    void refresh_heuristic() noexcept;
    [[nodiscard]] std::int32_t weight(TileCoord c) const noexcept { return weight_[index(c)]; }

    // Cost of a valid step from c in direction d.
    [[nodiscard]] std::int32_t step_cost(TileCoord c, const Direction& d) const noexcept {
        const std::size_t ci = index(c);
        const std::size_t ni = index({c.x + d.dx, c.y + d.dy});
        return weighted_step(d.cost, weight_[ci], weight_[ni]);
    }
    // Consistent lower bound of the cost from a to b.
    [[nodiscard]] std::int32_t heuristic(TileCoord a, TileCoord b) const noexcept {
        const std::int32_t dx = a.x > b.x ? a.x - b.x : b.x - a.x;
        const std::int32_t dy = a.y > b.y ? a.y - b.y : b.y - a.y;
        const std::int32_t lo = dx < dy ? dx : dy;
        const std::int32_t hi = dx < dy ? dy : dx;
        return min_straight_ * hi + (min_diagonal_ - min_straight_) * lo;
    }

    // Can one go from c to c + d in one step? (includes the no-corner-cutting rule)
    [[nodiscard]] bool can_step(TileCoord c, const Direction& d) const noexcept;

    // Connected component of the tile (0 = not passable). Two tiles are mutually
    // reachable if and only if they share a component.
    [[nodiscard]] std::uint32_t component(TileCoord c) const noexcept { return passable(c) ? comp_[index(c)] : 0; }
    // Tiles of a component (0 if it does not exist).
    [[nodiscard]] std::uint32_t component_size(std::uint32_t component) const noexcept {
        return component < comp_size_.size() ? comp_size_[component] : 0;
    }

    // Passable tile nearest to target (BFS in rings) within the requested
    // component. nullopt if there is none within a radius of max_radius tiles.
    [[nodiscard]] std::optional<TileCoord> nearest_in_component(TileCoord target, std::uint32_t component,
                                                                std::int32_t max_radius) const;

private:
    void label_components();

    std::int32_t width_;
    std::int32_t height_;
    std::vector<std::uint8_t> terrain_pass_;
    std::vector<std::uint8_t> blocked_;
    std::vector<std::uint8_t> pass_;  // terrain_pass_ && !blocked_
    std::vector<std::int32_t> terrain_weight_;
    std::vector<std::int32_t> weight_;  // that of the terrain or of the road covering it
    std::int32_t min_weight_ = kWeightUnit;
    std::int32_t min_straight_ = kStraightCost;
    std::int32_t min_diagonal_ = kDiagonalCost;
    std::vector<std::uint32_t> comp_;
    std::vector<std::uint32_t> comp_size_;  // per component; [0] unused
};

// Rectangle of tiles [x0, x1) x [y0, y1) a search is restricted to.
struct SearchRect {
    std::int32_t x0 = 0;
    std::int32_t y0 = 0;
    std::int32_t x1 = 0;
    std::int32_t y1 = 0;

    [[nodiscard]] constexpr bool contains(TileCoord c) const noexcept {
        return c.x >= x0 && c.y >= y0 && c.x < x1 && c.y < y1;
    }
};

// Optional mask of allowed sectors within the rectangle (for flow fields).
struct SectorMask {
    std::span<const std::uint8_t> allowed;  // one byte per sector, row by row
    std::int32_t sector_size = 0;
    std::int32_t sectors_w = 0;

    [[nodiscard]] bool contains(TileCoord c) const noexcept {
        if (allowed.empty()) {
            return true;
        }
        const auto s = static_cast<std::size_t>((c.y / sector_size) * sectors_w + c.x / sector_size);
        return allowed[s] != 0;
    }
};

// Reusable searches over the grid. The buffers are reserved once (W*H) and
// invalidated with a generation stamp, so each query costs O(visited nodes).
class GridSearch {
public:
    explicit GridSearch(std::int32_t width, std::int32_t height);

    // A* from start to goal within rect. Returns the cost or nullopt. If path is not
    // null, it receives the tiles from the one after start up to goal included.
    std::optional<std::int32_t> astar(const PassGrid& grid, TileCoord start, TileCoord goal, const SearchRect& rect,
                                      std::vector<TileCoord>* path);

    // Dijkstra from source within rect (and the mask). The costs remain
    // available in cost_at() until the next search.
    void dijkstra(const PassGrid& grid, TileCoord source, const SearchRect& rect, const SectorMask& mask = {});

    [[nodiscard]] std::int32_t cost_at(const PassGrid& grid, TileCoord c) const noexcept;

    // Total nodes expanded since creation: measures the work for the budget.
    [[nodiscard]] std::int64_t expanded_total() const noexcept { return expanded_total_; }

private:
    struct HeapNode {
        std::int32_t f;
        std::int32_t h;
        std::uint32_t index;
    };

    void begin(std::size_t tile_count);
    void push(HeapNode n);
    HeapNode pop();
    [[nodiscard]] bool visited(std::size_t i) const noexcept { return stamp_[i] == generation_; }

    std::vector<std::uint32_t> stamp_;
    std::vector<std::int32_t> g_;
    std::vector<std::uint32_t> parent_;
    std::vector<std::uint8_t> closed_;
    std::vector<HeapNode> heap_;
    std::uint32_t generation_ = 0;
    std::int64_t expanded_total_ = 0;
};

}  // namespace realms::sim
