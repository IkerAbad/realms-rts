#pragma once

// Siege ladders (B4). Infantry able to climb (UnitType::climbs) can take
// a stretch of enemy wall (BuildingType::climbable) with the Climb order: it pays for the ladder
// (ladder_cost, from the player's store), goes to the foot of the wall, climbs for climb_ticks
// —without fighting and more exposed: the damage it takes rises to exposed_percent— and comes down on the
// other side, on the tile opposite the one it climbed from. If that tile is occupied or closed,
// the climb fails and it stays at the foot of the wall.
//
// Determinism: iterated in view order, with arrivals sorted by entity.

#include <cstdint>
#include <span>
#include <vector>

#include <entt/entity/registry.hpp>

#include "sim/economy.hpp"
#include "sim/movement.hpp"
#include "sim/tick.hpp"
#include "sim/units.hpp"

namespace realms::sim {

class StateHasher;

// Unit climbing a stretch of wall: on its way to it (timer < 0) or climbing.
struct Climbing {
    entt::entity wall = entt::null;
    TileCoord wall_tile;
    TileCoord from;                // tile it climbs from
    std::int32_t timer = -1;       // ticks climbing (-1: not there yet)
    std::uint32_t move_order = 0;
    std::int32_t approaches = 0;   // arrivals without reaching it (on the second, it gives up)
};

// data/config/engine.toml, section [climb].
struct ClimbParams {
    Stock ladder_cost{};
    std::int32_t climb_ticks = 1;
    Fixed reach;                   // clearance between the unit and the wall to start climbing
    std::int32_t exposed_percent = 100;
};

struct ClimbTickStats {
    std::int32_t climbed = 0;  // escaladas logradas este tick
    std::int32_t failed = 0;   // failed climbs (there was nowhere to come down)
};

class ClimbSystem {
public:
    ClimbSystem(const ClimbParams& params, std::vector<UnitType> units, std::vector<BuildingType> buildings);

    // Climb: those able to climb go to the wall, if the player pays for their ladders. Any
    // other order (except the stance) cancels the climb in progress.
    void apply(entt::registry& registry, MovementSystem& movement, EconomySystem& economy, const Command& command,
               std::span<const entt::entity> units, std::uint32_t& next_order_id, Tick tick);
    void update(entt::registry& registry, MovementSystem& movement, const EconomySystem& economy,
                std::uint32_t& next_order_id, Tick tick);

    [[nodiscard]] bool is_climbable(const entt::registry& registry, entt::entity b, PlayerId attacker) const;
    [[nodiscard]] const ClimbParams& params() const noexcept { return params_; }
    [[nodiscard]] const ClimbTickStats& last_stats() const noexcept { return stats_; }
    void hash_into(StateHasher& h, const entt::registry& registry) const;

private:
    ClimbParams params_;
    std::vector<UnitType> units_;
    std::vector<BuildingType> buildings_;
    ClimbTickStats stats_;
};

}  // namespace realms::sim
