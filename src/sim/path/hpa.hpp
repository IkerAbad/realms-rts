#pragma once

// HPA* (Botea, Müller and Schaeffer, 2004): the map is divided into square sectors;
// on each border shared by two sectors, each contiguous passable stretch
// becomes one or more portals (two nodes, one on each side, joined by a straight step).
// Within each sector the distances between its nodes are precomputed. A long
// query is an A* over that small graph; the fine path is refined by stretches, each
// one bounded to one or two sectors.
//
// When the occupancy or the weight of tiles changes (M3: buildings, felled
// trees; C4: roads), rebuild() redoes the graph reusing the internal edges
// of the untouched sectors. The result is identical, node by node and edge by edge,
// to building it from scratch.

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "sim/path/grid.hpp"

namespace realms::sim {

struct HpaParams {
    std::int32_t sector_size = 0;        // tiles per side of the sector
    std::int32_t max_portal_width = 0;   // a wider stretch is split into several portals
};

class HpaGraph {
public:
    HpaGraph(const PassGrid& grid, const HpaParams& params, GridSearch& search);

    // Rebuilds the graph after passability changes. dirty_sectors (one byte per
    // sector) marks the sectors with some changed tile. Portals are detected again
    // on all borders (cheap: it only walks the borders); the internal Dijkstras
    // are repeated only in the dirty sectors and in those whose set of nodes
    // changed. Returns how many sectors recomputed their internal edges.
    std::int32_t rebuild(const PassGrid& grid, std::span<const std::uint8_t> dirty_sectors, GridSearch& search);

    // Waypoints from start (excluded) to goal (included): intermediate portal
    // tiles and the destination. nullopt if goal is not reachable from start.
    [[nodiscard]] std::optional<std::vector<TileCoord>> find_waypoints(const PassGrid& grid, TileCoord start,
                                                                       TileCoord goal, GridSearch& search);

    // Fine path between two consecutive waypoints (same sector or neighbouring
    // sectors): A* bounded to the box of both sectors.
    [[nodiscard]] std::optional<std::int32_t> refine(const PassGrid& grid, TileCoord from, TileCoord to,
                                                     GridSearch& search, std::vector<TileCoord>& out) const;

    [[nodiscard]] std::int32_t sector_of(TileCoord c) const noexcept {
        return (c.y / params_.sector_size) * sectors_w_ + c.x / params_.sector_size;
    }
    [[nodiscard]] SearchRect sector_rect(std::int32_t sector) const noexcept;
    [[nodiscard]] std::int32_t sectors_w() const noexcept { return sectors_w_; }
    [[nodiscard]] std::int32_t sectors_h() const noexcept { return sectors_h_; }
    [[nodiscard]] std::int32_t sector_size() const noexcept { return params_.sector_size; }
    [[nodiscard]] std::size_t node_count() const noexcept { return nodes_.size(); }
    [[nodiscard]] std::size_t edge_count() const noexcept { return edge_to_.size(); }
    [[nodiscard]] TileCoord node_tile(std::size_t n) const noexcept { return nodes_[n].tile; }
    [[nodiscard]] std::size_t sector_count() const noexcept { return sector_nodes_.size(); }

    // Exact structural comparison (tests: incremental against from scratch).
    [[nodiscard]] bool same_graph(const HpaGraph& other) const noexcept;

private:
    struct Node {
        TileCoord tile;
        std::int32_t sector;
    };
    struct TempEdge {
        std::uint32_t node;
        std::int32_t cost;
    };
    // Internal edge of a sector in local indices (position in sector_nodes_[s]):
    // it does not depend on the global numbering, so it survives a rebuild.
    struct IntraEdge {
        std::uint32_t from;
        std::uint32_t to;
        std::int32_t cost;
    };

    std::uint32_t add_node(const PassGrid& grid, TileCoord tile);
    void add_portals_on_border(const PassGrid& grid, std::vector<std::vector<TempEdge>>& adj, bool vertical_border,
                               std::int32_t fixed, std::int32_t from, std::int32_t to);
    void connect_temp(const PassGrid& grid, TileCoord tile, GridSearch& search, std::vector<TempEdge>& out) const;

    HpaParams params_;
    std::int32_t sectors_w_ = 0;
    std::int32_t sectors_h_ = 0;
    std::vector<Node> nodes_;
    std::vector<std::int32_t> tile_to_node_;               // -1 if the tile is not a node
    std::vector<std::vector<std::uint32_t>> sector_nodes_;
    std::vector<std::vector<IntraEdge>> sector_intra_;
    // Edges in CSR format: those of n are in [edge_begin_[n], edge_begin_[n + 1]).
    std::vector<std::uint32_t> edge_begin_;
    std::vector<std::uint32_t> edge_to_;
    std::vector<std::int32_t> edge_cost_;

    // Buffers of the abstract search (stamped by generation, like GridSearch).
    std::vector<std::uint32_t> stamp_;
    std::vector<std::int32_t> g_;
    std::vector<std::uint32_t> parent_;
    std::vector<std::uint8_t> closed_;
    std::uint32_t generation_ = 0;
};

}  // namespace realms::sim
