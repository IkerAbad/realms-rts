#pragma once

// Tower garrisons (B4). Combat units go to an own tower (Garrison
// order) and enter if there is room. Inside they do not move and cannot be attacked; the
// ranged units shoot from the top, with the tower's height levels added to those
// of the terrain (B2). Any other order takes them out, as does emptying the tower (Garrison
// with kUngarrison); if the tower falls, the garrison comes out around it.
//
// Determinism: iterated in view order; the places are counted before
// letting anyone in and are assigned in entity order.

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

// Unit of a tower's garrison: on its way to it (inside = false) or inside (no
// Velocity: movement does not see it).
struct Garrisoned {
    entt::entity tower = entt::null;
    Footprint tower_footprint;     // to get out even if the tower no longer exists
    bool inside = false;
    std::uint32_t move_order = 0;  // on the way to the tower
    std::int32_t approaches = 0;   // arrivals without reaching it (on the second, it gives up)
};

// data/config/engine.toml, section [garrison].
struct GarrisonParams {
    Fixed enter_reach;  // clearance between the unit and the tower's footprint to enter
};

class GarrisonSystem {
public:
    GarrisonSystem(const GarrisonParams& params, std::vector<UnitType> units, std::vector<BuildingType> buildings);

    // Before the other systems: that way whoever was inside comes out and can carry out the order.
    void apply(entt::registry& registry, MovementSystem& movement, const EconomySystem& economy,
               const Command& command, std::span<const entt::entity> units, std::uint32_t& next_order_id,
               Tick tick);
    void update(entt::registry& registry, MovementSystem& movement, const EconomySystem& economy,
                std::uint32_t& next_order_id, Tick tick);

    // Can garrison (a combat unit that is not a villager, baggage or an engine).
    [[nodiscard]] bool can_garrison(const entt::registry& registry, entt::entity e) const;
    [[nodiscard]] bool is_tower(const entt::registry& registry, entt::entity b, PlayerId player) const;
    // Height levels given by the tower e is in (0 if it is not inside any).
    [[nodiscard]] std::int32_t tower_levels(const entt::registry& registry, entt::entity e) const;
    void hash_into(StateHasher& h, const entt::registry& registry) const;

private:
    void enter(entt::registry& registry, entt::entity e, Garrisoned& g) const;
    void leave(entt::registry& registry, const MovementSystem& movement, const EconomySystem& economy,
               entt::entity e) const;
    [[nodiscard]] std::int32_t inside_count(const entt::registry& registry, entt::entity tower) const;

    GarrisonParams params_;
    std::vector<UnitType> units_;
    std::vector<BuildingType> buildings_;
};

}  // namespace realms::sim
