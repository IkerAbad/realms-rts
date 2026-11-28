#pragma once

// Disease in camp (H3). In wars of the past, disease could kill more than weapons:
// a besieging army, "encamped in possibly squalid field conditions", could end up
// suffering "the disease and starvation intended for the besieged" (Wikipedia,
// "Siege"). It spreads through "contamination of food and water with feces due to poor
// sanitation" (Wikipedia, "Dysentery").
//
// Rule, every check_every_ticks:
//   - A troop (with morale) that is stopped and not admitted is exposed if its cell of
//     cell_tiles x cell_tiles and the 8 around it hold crowd_troops or more stopped troops of its
//     owner: the crowded camp. Counting the neighbours too keeps the edge of
//     a cell from splitting the camp into pieces that fall short. Each sick troop around (up to
//     contagion_max_sick) adds contagion_percent to the exposure; an own medical post
//     within care_radius_tiles (hygiene, nurses) leaves it at
//     care_exposure_percent.
//   - Without a crowded camp (on the move, or with room) exposure falls at the same rate.
//   - With exposure above its threshold, it falls sick. The threshold is sick_after_ticks
//     plus up to sick_spread_percent, different for each unit (from its entity number):
//     a whole camp does not fall sick at once.
//   - While sick, for illness_ticks it hits and marches worse (combat.sick_attack_percent,
//     movement.sick_speed_percent) and loses 1 health every sick_hp_interval_ticks;
//     it can die. Admitted to a medical post it loses no health and heals
//     ward_recovery_percent faster. On recovering, exposure goes back to 0.
//
// Units that are never exposed carry no Sickness component: without crowded
// camps, the state and the hash are the usual ones.

#include <cstdint>
#include <vector>

#include <entt/entity/registry.hpp>

#include "sim/economy.hpp"
#include "sim/tick.hpp"
#include "sim/units.hpp"

namespace realms::sim {

class StateHasher;

// data/config/engine.toml, section [disease].
struct DiseaseParams {
    bool enabled = false;
    std::int32_t check_every_ticks = 1;
    std::int32_t cell_tiles = 1;
    std::int32_t crowd_troops = 1;
    std::int32_t sick_after_ticks = 1;
    std::int32_t sick_spread_percent = 0;
    std::int32_t contagion_percent = 0;
    std::int32_t contagion_max_sick = 0;
    std::int32_t care_radius_tiles = 0;
    std::int32_t care_exposure_percent = 100;
    std::int32_t illness_ticks = 1;
    std::int32_t sick_hp_interval_ticks = 0;  // 0: no quita vida
    std::int32_t ward_recovery_percent = 100;
};

struct DiseaseTickStats {
    std::int32_t exposed = 0;    // troops in a crowded camp this tick
    std::int32_t sick = 0;       // enfermas ahora
    std::int32_t fell_sick = 0;  // han enfermado este tick
    std::int32_t recovered = 0;  // han sanado este tick
    std::int32_t died = 0;       // dead of disease this tick
};

class DiseaseSystem {
public:
    DiseaseSystem(const DiseaseParams& params, std::vector<UnitType> units, std::vector<BuildingType> buildings,
                  std::int32_t width, std::int32_t height, std::int32_t players);

    void update(entt::registry& registry, EconomySystem& economy, Tick tick);

    [[nodiscard]] const DiseaseParams& params() const noexcept { return params_; }
    [[nodiscard]] const DiseaseTickStats& last_stats() const noexcept { return stats_; }
    // Exposure threshold of this unit (sick_after_ticks plus its share of the spread).
    [[nodiscard]] std::int32_t threshold(entt::entity e) const noexcept;

    void hash_into(StateHasher& h, const entt::registry& registry) const;

private:
    [[nodiscard]] std::size_t cell_of(TileCoord t, PlayerId player) const noexcept;
    // Sum of v in the cell of t and the 8 around it, for the player.
    [[nodiscard]] std::int32_t around(const std::vector<std::int32_t>& v, TileCoord t, PlayerId player) const noexcept;

    DiseaseParams params_;
    std::vector<UnitType> units_;
    std::vector<BuildingType> buildings_;
    std::int32_t cells_x_ = 1;
    std::int32_t cells_y_ = 1;
    std::int32_t players_ = 1;
    std::vector<std::int32_t> crowd_;  // stopped troops per cell and player
    std::vector<std::int32_t> sick_;   // de ellas, enfermas
    std::vector<entt::entity> dead_;
    DiseaseTickStats stats_;
};

}  // namespace realms::sim
