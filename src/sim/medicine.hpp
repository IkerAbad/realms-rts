#pragma once

// Medicine: medical posts, nurses and wounds. A wounded unit does not go back into combat on its own:
// it has to be taken to a medical post (Treat order). Admitted, it is out of action and without
// belongings (it loses rations and ammunition), it can be attacked and, if the post falls, it dies.
// It is healed by time (rest) and by nurses: villagers tending the post (Tend
// order), each one to a few patients. The quality of the post (care_percent) scales
// the rate, and its reach (heal_to_percent) says how far it heals: an aid post
// only stabilises. Patients eat like a villager, from the player's store; without
// food they do not improve. On discharge, without belongings, they take time to regroup and arm.
//
// Outside the posts, only light wounds heal on their own, and when calm: a
// curable unit, fed, with health above light_wound_percent and no recent damage.
//
// Determinism: iterated in view order; the care of each post is
// assigned in entity order.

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

// data/config/engine.toml, section [medicine].
struct MedicineParams {
    std::int32_t bed_heal_milli_per_tick = 0;    // rest: thousandths of health per tick
    std::int32_t nurse_heal_milli_per_tick = 0;  // what being tended adds
    std::int32_t patients_per_nurse = 1;
    std::int32_t patient_ration_ticks = 1;       // a patient eats like a villager
    std::int32_t reorganize_ticks = 0;           // after discharge, unable to attack
    Fixed care_reach;                            // clearance between the unit and the post's footprint
    // Light wounds: with health at this % or more they heal on their own, 1 point every
    // natural_heal_interval_ticks (0 = never), if it has taken no damage in calm_ticks.
    std::int32_t light_wound_percent = 0;
    std::int32_t natural_heal_interval_ticks = 0;
    std::int32_t calm_ticks = 0;
};

struct MedicineTickStats {
    std::int32_t patients = 0;     // admitted
    std::int32_t admitted = 0;     // admissions this tick
    std::int32_t discharged = 0;   // discharges this tick
    std::int32_t died = 0;         // dead when their post fell
};

class MedicineSystem {
public:
    MedicineSystem(const MedicineParams& params, const Stock& ration_cost, std::vector<UnitType> units,
                   std::vector<BuildingType> buildings);

    // Treat: curable wounded units go to the post. Any other order (except the
    // stance) takes out of it whoever was admitted, who will have to regroup.
    void apply(entt::registry& registry, MovementSystem& movement, const Command& command,
               std::span<const entt::entity> units, std::uint32_t& next_order_id, Tick tick);
    void update(entt::registry& registry, MovementSystem& movement, EconomySystem& economy,
                std::uint32_t& next_order_id, Tick tick);

    // Health up to which a post heals a unit with that maximum health.
    [[nodiscard]] std::int32_t heal_target(const BuildingType& post, std::int32_t max_hp) const noexcept;
    [[nodiscard]] bool is_post(const entt::registry& registry, entt::entity b, PlayerId player) const;
    [[nodiscard]] const MedicineParams& params() const noexcept { return params_; }
    [[nodiscard]] const MedicineTickStats& last_stats() const noexcept { return stats_; }
    void hash_into(StateHasher& h, const entt::registry& registry) const;

private:
    void discharge(entt::registry& registry, entt::entity e) const;
    void update_patients(entt::registry& registry, MovementSystem& movement, EconomySystem& economy,
                         std::uint32_t& next_order_id, Tick tick);
    void natural_healing(entt::registry& registry, Tick tick) const;

    MedicineParams params_;
    Stock ration_cost_;
    std::vector<UnitType> units_;
    std::vector<BuildingType> buildings_;
    std::vector<entt::entity> scratch_;
    std::vector<entt::entity> dead_;
    MedicineTickStats stats_;
};

}  // namespace realms::sim
