#pragma once

// Fire in buildings. Without siege weapons a building cannot be damaged: the other
// units set it on fire (each blow, torch or fire arrow, fans its
// intensity). A fire below the sustain intensity goes out on its own; above it
// it grows by itself, burns health in proportion to its intensity and, when very lively,
// sets the neighbouring wooden buildings alight. Any unit can put it out
// (Extinguish), each type with its own efficiency.
//
// Wood burns until it falls. In stone the fire consumes roof and interior: when
// health falls to stone_floor_percent the building is left burnt (unusable) and
// standing, and the fire dies out for lack of fuel.
//
// Determinism: the contributions of a tick (blows, putting out, spreading) are accumulated and
// applied at once; fallen buildings are removed at the end.

#include <cstdint>
#include <span>
#include <vector>

#include <entt/entity/registry.hpp>

#include "sim/economy.hpp"
#include "sim/fixed.hpp"
#include "sim/movement.hpp"
#include "sim/tick.hpp"
#include "sim/units.hpp"

namespace realms::sim {

class StateHasher;

// data/config/engine.toml, section [fire]. Intensities on a 0..max_intensity scale.
struct FireParams {
    std::int32_t max_intensity = 1;
    std::int32_t sustain_intensity = 0;  // below it, the fire dwindles and goes out on its own
    std::int32_t decay_per_tick = 0;     // how much it dwindles per tick below sustain (or with no fuel)
    std::int32_t growth_wood_per_tick = 0;
    std::int32_t growth_stone_per_tick = 0;
    // Health burnt per tick at maximum intensity, in thousandths of a health point.
    std::int32_t burn_wood_milli_per_tick = 0;
    std::int32_t burn_stone_milli_per_tick = 0;
    std::int32_t stone_floor_percent = 0;  // fire does not bring stone below this % of its health
    std::int32_t spread_intensity = 0;     // from this intensity it sets wooden neighbours alight
    std::int32_t spread_per_tick = 0;      // fire passed to each neighbour per tick
    std::int32_t spread_gap_tiles = 0;     // neighbours: at this distance or less from the footprint
    Fixed extinguish_reach;                // clearance between the unit and the footprint to put out the fire
};

// Active fire in a building.
struct Fire {
    std::int32_t intensity = 0;
    std::int32_t burn_acc = 0;  // thousandths of health burnt not yet deducted
};

// Unit putting out an own building.
struct Extinguisher {
    entt::entity building = entt::null;
    std::uint32_t move_order = 0;  // own movement to the building (0 = none)
};

struct FireTickStats {
    std::int32_t burning = 0;
    std::int32_t ignited = 0;   // new fires this tick (blows or spreading)
    std::int32_t burned_down = 0;
    std::int32_t gutted = 0;    // stone buildings burnt this tick
};

class FireSystem {
public:
    FireSystem(const FireParams& params, std::vector<UnitType> units, std::vector<BuildingType> buildings);

    // Extinguish assigns the task; any other order on units cancels it.
    void apply(entt::registry& registry, MovementSystem& movement, const Command& command,
               std::span<const entt::entity> units, std::uint32_t& next_order_id, Tick tick);
    // Fire contribution to a building (incendiary blow). Applied in the next update().
    void add_heat(entt::entity building, std::int32_t amount);
    void update(entt::registry& registry, MovementSystem& movement, EconomySystem& economy,
                std::uint32_t& next_order_id, Tick tick);

    [[nodiscard]] const FireParams& params() const noexcept { return params_; }
    [[nodiscard]] const FireTickStats& last_stats() const noexcept { return stats_; }
    void hash_into(StateHasher& h, const entt::registry& registry) const;

private:
    struct Heat {
        entt::entity building;
        std::int32_t amount;  // positive: fans; negative: puts out
    };

    void update_extinguishers(entt::registry& registry, MovementSystem& movement, std::uint32_t& next_order_id,
                              Tick tick);
    void spread_from(const entt::registry& registry, const EconomySystem& economy, entt::entity building);

    FireParams params_;
    std::vector<UnitType> units_;
    std::vector<BuildingType> buildings_;
    std::vector<Heat> heat_;
    std::vector<entt::entity> scratch_;
    std::vector<entt::entity> spread_seen_;
    FireTickStats stats_;
};

}  // namespace realms::sim
