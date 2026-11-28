#pragma once

// Supply (M6): rations, ammunition and convoys. Each unit uses up rations over
// time (cavalry, fodder too) and ranged units, ammunition when shooting. They are
// restocked gradually next to an own source, which pays for what it gives:
//   - a building that resupplies (town centre, mill, barracks): from the player's store;
//   - a field camp: from its own store, which the convoys fill;
//   - a loaded pack mule or cart: from its load (a mobile depot; its animals
//     also eat from it).
// An army far from home lives on what it carries and what reaches it.
//
// Without rations, the unit is hungry: its attack falls (CombatParams) and
// villagers work more slowly (EconomyParams). If hunger lasts, troops
// lose health until they die; villagers do not.
//
// Convoys: the Convoy order to a camp makes the baggage load at the nearest home
// building that resupplies, unload at the camp and repeat; to another
// building that resupplies, it loads there and stays.
//
// Determinism: iterated in view order; each unit checks whether it can
// restock once every resupply_interval_ticks, spread by id.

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

// data/config/engine.toml, section [supply].
struct SupplyParams {
    std::int32_t resupply_radius_tiles = 0;    // maximum distance to the source (footprint or baggage)
    std::int32_t resupply_interval_ticks = 1;  // each unit restocks at most once per interval
    Stock ration_cost{};                       // cost of each ration restocked
    std::int32_t starve_after_ticks = 0;       // hunger endured without losing health
    std::int32_t starve_hp_interval_ticks = 1; // afterwards, 1 health every so many ticks
    // Convoys: split of the load by resource (in %, adding up to 100), ticks it takes to
    // load or unload and clearance between the baggage and the building's footprint.
    Stock convoy_mix{};
    std::int32_t load_ticks = 0;
    Fixed convoy_reach;
    // Foraging and pillage (C2): troops that are stopped, not fighting and with rations to fill
    // help themselves within forage_reach_tiles: from the grain of enemy farms (which empty),
    // from the rival's food next to their food stores (it pillages it) and, otherwise, from the
    // forest, free but only one ration every forest_forage_ticks.
    bool forage = false;
    std::int32_t forage_reach_tiles = 0;
    std::int32_t forest_forage_ticks = 1;
};

// Own store of a field camp.
struct SupplyStore {
    Stock stock{};
};

enum class ConvoyTask : std::uint8_t { Idle, Load, Unload };

// Baggage: what it carries and its route.
struct Carrier {
    Stock load{};
    ConvoyTask task = ConvoyTask::Idle;
    entt::entity home = entt::null;  // building where it loads (null: the nearest one that resupplies)
    entt::entity camp = entt::null;  // camp it carries to (null: it stays where it loaded)
    std::int32_t timer = 0;          // ticks cargando o descargando
    std::uint32_t move_order = 0;    // own movement in progress (0 = none)
};

struct SupplyTickStats {
    std::int32_t rations_issued = 0;
    std::int32_t ammo_issued = 0;
    std::int32_t hungry = 0;
    std::int32_t starved = 0;   // dead of hunger this tick
    std::int32_t loaded = 0;    // cargas de bagaje completadas
    std::int32_t unloaded = 0;  // descargas en campamentos
    std::int32_t pillaged = 0;  // rations taken from the enemy (farms and stores)
    std::int32_t foraged = 0;   // raciones sacadas del bosque
};

class SupplySystem {
public:
    SupplySystem(const SupplyParams& params, std::vector<UnitType> units, std::vector<BuildingType> buildings);

    // Convoy assigns the route to the baggage; any other order cancels it (it keeps the load).
    void apply(entt::registry& registry, MovementSystem& movement, const Command& command,
               std::span<const entt::entity> units, std::uint32_t& next_order_id, Tick tick);
    void update(entt::registry& registry, MovementSystem& movement, EconomySystem& economy,
                std::uint32_t& next_order_id, Tick tick);
    // Rations pillaged from player p (statistic; not part of the state).
    [[nodiscard]] std::int32_t pillaged_from(PlayerId p) const noexcept {
        return p < pillaged_from_.size() ? pillaged_from_[p] : 0;
    }

    // Own building that resupplies within the unit's reach, or null. Villagers also eat
    // where they unload: any own store in use will do for them.
    [[nodiscard]] entt::entity source_near(const entt::registry& registry, const EconomySystem& economy,
                                           PlayerId player, FVec2 pos, bool worker) const;

    [[nodiscard]] const SupplyParams& params() const noexcept { return params_; }
    // Campaign season (H2): % of the forest's forage (0: nothing) and of what the troops eat.
    void set_season(std::int32_t forage_percent, std::int32_t ration_percent) noexcept {
        forage_percent_ = forage_percent;
        ration_percent_ = ration_percent;
    }
    [[nodiscard]] const SupplyTickStats& last_stats() const noexcept { return stats_; }
    void hash_into(StateHasher& h, const entt::registry& registry) const;

private:
    struct CarrierSeen {
        entt::entity entity;
        PlayerId owner;
        FVec2 pos;
    };

    void update_carriers(entt::registry& registry, MovementSystem& movement, EconomySystem& economy,
                         std::uint32_t& next_order_id, Tick tick);
    // Within reach of the footprint; otherwise, it moves closer (an order of its own each time it loses it).
    bool approach(entt::registry& registry, MovementSystem& movement, entt::entity e, Carrier& c,
                  const Footprint& f, std::uint32_t& next_order_id, Tick tick) const;
    [[nodiscard]] bool is_home(const entt::registry& registry, entt::entity b, PlayerId player) const;
    [[nodiscard]] bool is_camp(const entt::registry& registry, entt::entity b, PlayerId player) const;
    [[nodiscard]] entt::entity nearest_home(const entt::registry& registry, PlayerId player, FVec2 pos) const;
    // Foraging and pillage (C2): one ration from whatever is near. true if it got it.
    bool forage(entt::registry& registry, MovementSystem& movement, EconomySystem& economy, entt::entity e,
                PlayerId player, FVec2 pos, Tick tick);
    void resupply(entt::registry& registry, EconomySystem& economy, entt::entity e, PlayerId player, FVec2 pos,
                  Supply& s, const SupplyStats& st);

    SupplyParams params_;
    std::int32_t forage_percent_ = 100;  // H2: season (100: no effect)
    std::int32_t ration_percent_ = 100;
    std::vector<UnitType> units_;
    std::vector<BuildingType> buildings_;
    std::vector<entt::entity> dead_;
    std::vector<entt::entity> scratch_;
    std::vector<CarrierSeen> carriers_;  // loaded baggage of this tick (mobile sources)
    std::vector<std::int32_t> pillaged_from_;  // per pillaged player
    SupplyTickStats stats_;
};

}  // namespace realms::sim
