#pragma once

// Fatigue (B3). Marching tires, more so on difficult terrain and at forced march; striking
// does too. Standing still, one rests. Tiredness takes away speed and attack, at most down to
// exhausted_*_percent with the unit exhausted. The forced march goes faster at the cost of
// tiring much more: Vegetius gives 20 miles in five hours at the military step and 24 at the "full
// step", and "If they exceed this pace, they no longer march but run" ("De re militari",
// book I).
//
// Determinism: iterated in view order; the blows, in the order in which
// combat leaves them.

#include <cstdint>
#include <span>
#include <vector>

#include <entt/entity/registry.hpp>

#include "sim/morale.hpp"
#include "sim/movement.hpp"
#include "sim/tick.hpp"
#include "sim/units.hpp"

namespace realms::sim {

class StateHasher;

// data/config/engine.toml, section [fatigue]. Rates in hundred-thousandths of tiredness
// (kFullFatigue = exhausted), scaled by 100 / stamina of the type.
struct FatigueParams {
    bool enabled = false;
    std::int32_t march_per_tick = 0;     // marching on flat ground, at normal pace
    std::int32_t strike = 0;             // per blow struck
    std::int32_t rest_per_tick = 0;      // stopped (not scaled: resting does not depend on stamina)
    std::int32_t forced_speed_percent = 100;
    std::int32_t forced_fatigue_percent = 100;
    std::int32_t exhausted_speed_percent = 100;
    std::int32_t exhausted_attack_percent = 100;
};

class FatigueSystem {
public:
    FatigueSystem(const FatigueParams& params, std::vector<UnitType> units);

    // SetStance with kind kPaceNormal or kPaceForced: the marching pace.
    void apply(entt::registry& registry, const Command& command, std::span<const entt::entity> units) const;
    // After the tick's movement: whoever moved gets tired (depending on the terrain they
    // stand on) and whoever did not rests; hits are the blows struck this tick.
    void update(entt::registry& registry, const MovementSystem& movement, std::span<const MoraleHit> hits) const;

    [[nodiscard]] bool enabled() const noexcept { return params_.enabled; }
    [[nodiscard]] const FatigueParams& params() const noexcept { return params_; }
    void hash_into(StateHasher& h, const entt::registry& registry) const;

private:
    void refresh(Fatigue& f) const noexcept;
    [[nodiscard]] std::int32_t scaled(UnitTypeId type, std::int64_t amount) const noexcept;

    FatigueParams params_;
    std::vector<UnitType> units_;
};

}  // namespace realms::sim
