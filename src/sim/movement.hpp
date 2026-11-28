#pragma once

// Movement system: orders, planning (HPA* and flow fields) and local
// avoidance (sampled RVO). Deterministic: integers and Fixed, fixed iteration order.

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <entt/entity/registry.hpp>

#include "sim/path/flow_field.hpp"
#include "sim/path/grid.hpp"
#include "sim/path/hpa.hpp"
#include "sim/units.hpp"

namespace realms::sim {

class StateHasher;

struct MovementTickStats {
    std::int64_t nodes_expanded = 0;
    std::int32_t paths_solved = 0;
    std::int32_t paths_pending = 0;
    std::int32_t flow_fields_built = 0;
    std::int32_t moving_units = 0;
    // Occupancy changes applied in this tick (M3).
    std::int32_t sectors_rebuilt = 0;
    std::int32_t paths_invalidated = 0;
};

class MovementSystem {
public:
    MovementSystem(const TileMap& map, std::span<const std::uint8_t> passable_by_terrain,
                   const MovementParams& params);

    // Resets the tick statistics; called before the orders are applied.
    void begin_tick() noexcept { stats_ = MovementTickStats{}; }
    // Move units to a tile: player orders and internal movements
    // (a villager going to the tree). Units already validated by the caller.
    void order_move(entt::registry& registry, std::span<const entt::entity> units, TileCoord target,
                    std::uint32_t order_id, Tick tick);
    static void stop(entt::registry& registry, std::span<const entt::entity> units);
    void update(entt::registry& registry, Tick tick);

    // Occupancy by static objects. The changes are accumulated and commit_grid_changes()
    // applies them all together: connected components, affected HPA* sectors, flow
    // fields whose corridor they touch, and paths in progress that now cross a
    // blocked tile (they are replanned).
    void set_blocked(TileCoord c, bool blocked);
    // Gate (B4): the tile can be crossed by owner's units and is closed to the
    // rest. kNoGate makes it a normal tile again.
    static constexpr std::int32_t kNoGate = -1;
    void set_gate(TileCoord c, std::int32_t owner);
    // Road (C4): % of speed on tile c (0 removes it: the terrain's comes back).
    // Pathfinding weighs it the same as marching (in commit_grid_changes).
    void set_road(TileCoord c, std::int32_t percent);
    // Campaign season (H2): % of the marching speed of all units.
    void set_march_percent(std::int32_t percent) noexcept { march_percent_ = percent; }
    // Can owner's unit enter tile c? (grid and gates)
    [[nodiscard]] bool can_enter(TileCoord c, std::int32_t owner) const noexcept;
    [[nodiscard]] bool grid_dirty() const noexcept { return grid_dirty_ || costs_dirty_; }
    void commit_grid_changes(entt::registry& registry);

    [[nodiscard]] const PassGrid& grid() const noexcept { return grid_; }
    [[nodiscard]] const HpaGraph& hpa() const noexcept { return hpa_; }
    [[nodiscard]] const MovementTickStats& last_stats() const noexcept { return stats_; }
    // Flow field of a unit, if it follows one (for the debug overlay).
    [[nodiscard]] const FlowField* flow_field_of(const MoveGoal& goal) const noexcept;

    void hash_into(StateHasher& h) const;

    // % of terrain speed at pos (B2; 100 without terrain in combat).
    [[nodiscard]] std::int32_t terrain_speed_percent(FVec2 pos) const noexcept;
    // Speed of unit e at pos according to the terrain (B2) and its tiredness and pace (B3).
    [[nodiscard]] Fixed effective_speed(const entt::registry& registry, entt::entity e, const Unit& unit,
                                        FVec2 pos) const noexcept;

private:
    struct CachedField {
        std::unique_ptr<FlowField> field;
        std::vector<std::uint8_t> corridor;  // allowed sectors: to rebuild it if the map changes
        std::uint32_t order_id = 0;
        Tick last_used = 0;
    };

    // Per-unit data of a tick, in a structure of arrays with a dense index.
    struct Scratch {
        std::vector<entt::entity> entity;
        std::vector<FVec2> pos;
        std::vector<FVec2> vel;
        std::vector<FVec2> pref;
        std::vector<Fixed> radius;
        std::vector<Fixed> speed;
        std::vector<std::uint32_t> order;   // 0 = no order
        std::vector<std::uint8_t> arrived;
        std::vector<std::int32_t> stuck;
        std::vector<std::int32_t> passing;   // ticks it has left passing through its own units
        std::vector<std::uint8_t> fighting;  // with a target or in attack-move
        std::vector<std::uint8_t> waiting;  // waiting for a path from the planner
        std::vector<Fixed> blob_radius;  // expected radius of the cluster of its order
        std::vector<FVec2> goal_point;
        std::vector<std::int32_t> owner;  // player (-1 ownerless): for the gates
        std::vector<FVec2> chosen;
        std::vector<FVec2> correction;
        // Spatial grid by counting sort: cell_start[c]..cell_start[c+1].
        std::vector<std::uint32_t> cell_start;
        std::vector<std::uint32_t> cell_units;
        std::vector<std::uint32_t> neighbors;  // max_neighbors per unit
        std::vector<std::uint32_t> neighbor_count;
    };

    void run_planner(entt::registry& registry);
    void enqueue_path(entt::entity e, PathFollow& follow);
    FVec2 preferred_velocity(entt::registry& registry, entt::entity e, FVec2 pos, const Unit& unit, MoveGoal& goal,
                             Tick tick);
    std::int32_t build_flow_field(entt::registry& registry, std::span<const entt::entity> units, TileCoord goal,
                                  std::uint32_t order_id, Tick tick);
    void build_spatial_grid(std::size_t n);
    void gather_neighbors(std::size_t n);
    FVec2 choose_velocity(std::size_t i) const;
    // Does i now pass through j? Only a head-on crossing between two of the same owner going
    // in opposite directions and not fighting: a standing guard, a front line or
    // whoever goes ahead in the same queue are not passed through.
    [[nodiscard]] bool passes_through(std::size_t i, std::size_t j) const noexcept {
        return s_.passing[i] > 0 && s_.owner[i] == s_.owner[j] && s_.owner[i] != kNoGate && s_.fighting[i] == 0 &&
               s_.fighting[j] == 0 && dot_wide(s_.pref[i], s_.pref[j]) < 0;
    }
    void integrate_and_separate(std::size_t n);

    [[nodiscard]] TileCoord tile_of(FVec2 p) const noexcept { return {p.x.floor_to_int(), p.y.floor_to_int()}; }
    [[nodiscard]] static FVec2 tile_center(TileCoord c) noexcept {
        return {Fixed::from_int(c.x) + Fixed::from_ratio(1, 2), Fixed::from_int(c.y) + Fixed::from_ratio(1, 2)};
    }

    MovementParams params_;
    std::int32_t width_ = 0;
    std::vector<std::int32_t> tile_speed_;
    std::int32_t march_percent_ = 100;  // H2: season (100: no effect)
    std::vector<std::int32_t> gate_owner_;  // per tile: owner of the gate (empty = none)
    std::vector<std::int32_t> road_;  // per tile: road speed % (empty = none)
    PassGrid grid_;
    GridSearch search_;
    HpaGraph hpa_;
    std::vector<CachedField> fields_;
    std::vector<std::uint8_t> dirty_sectors_;
    bool grid_dirty_ = false;
    bool costs_dirty_ = false;  // tile weights (roads): they do not change passability
    std::vector<entt::entity> path_queue_;
    std::size_t queue_head_ = 0;
    Scratch s_;
    MovementTickStats stats_;
};

}  // namespace realms::sim
