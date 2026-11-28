#pragma once

// Morale and rout (B1). Ancient and medieval battles were decided more by
// flight than by the death of everyone: the loser suffered almost all its casualties in the
// pursuit, and what caused the flight was fear, above all of an attack on the
// flank or the rear (Ardant du Picq, "Battle Studies").
//
// Each combat unit with resolve (UnitType::morale_resolve > 0) has a morale from
// 0 to kFullMorale. It falls with nearby own casualties, the blows taken (much more
// if they come from the flank or the rear, that is, from someone not in front), the
// comrades fleeing nearby (panic is contagious), being outnumbered,
// hunger and the death of a hero; at night, everything weighs more. It rises with calm, with
// comrades around, with a hero nearby and with enemy casualties. The resolve of the
// type scales the losses: the levy gives way before the knight.
//
// Below rout_below the unit routs (Routing): it stops fighting, flees far
// from the enemy and does not obey orders. It rallies when its morale returns to rally_above and it has no
// enemies within rally_safe_tiles; then it regroups for a while (Reorganizing).
//
// Determinism: the events of the tick (blows and casualties) are applied in the order in which
// combat leaves them (sorted); the periodic review, of all units at once
// every interval_ticks, iterates a spatial grid ordered by counting sort. Ticks with no
// events or review cost nothing.

#include <cstdint>
#include <span>
#include <vector>

#include <entt/entity/registry.hpp>

#include "sim/economy.hpp"
#include "sim/fixed.hpp"
#include "sim/fmath.hpp"
#include "sim/movement.hpp"
#include "sim/tick.hpp"
#include "sim/units.hpp"

namespace realms::sim {

class StateHasher;

inline constexpr std::int32_t kFullMorale = 1000;

// data/config/engine.toml, section [morale]. Losses and gains are thousandths of
// morale; losses are scaled by 100 / morale_resolve of the type.
struct MoraleParams {
    bool enabled = false;
    std::int32_t interval_ticks = 1;  // review of all units every so many ticks
    std::int32_t rout_below = 0;
    std::int32_t rally_above = 0;
    Fixed awareness_radius;           // tiles: casualties, comrades and enemies that count
    Fixed rally_safe_radius;          // with no enemies at this distance it can rally
    // Sucesos.
    std::int32_t casualty_loss = 0;       // per nearby own casualty
    std::int32_t enemy_casualty_gain = 0; // per nearby enemy casualty
    std::int32_t hit_loss = 0;            // per blow taken from the front
    std::int32_t flank_hit_loss = 0;      // per blow taken from the flank or rear
    std::int32_t hero_death_loss = 0;     // an own hero dies
    Fixed hero_death_radius;
    // Periodic review.
    std::int32_t contagion_loss = 0;      // per nearby routing comrade
    std::int32_t outnumbered_loss = 0;    // more enemies than comrades nearby
    std::int32_t hungry_loss = 0;
    std::int32_t calm_ticks = 0;          // taking no damage: calm
    std::int32_t calm_gain = 0;
    std::int32_t comrade_gain = 0;        // per nearby comrade (up to comrade_cap), when calm
    std::int32_t comrade_cap = 0;
    std::int32_t hero_gain = 0;           // own hero nearby (aura), when calm
    std::int32_t hero_loss_percent = 100; // with a hero nearby, losses at this %
    std::int32_t night_loss_percent = 100;
    std::int32_t routing_gain = 0;        // huyendo, sin enemigos cerca
    // Huida.
    std::int32_t flee_tiles = 0;
    std::int32_t flee_repath_ticks = 1;
    std::int32_t rally_reorganize_ticks = 0;
};

// Combat event that weighs on morale.
struct MoraleHit {
    entt::entity target = entt::null;
    entt::entity attacker = entt::null;
};

struct MoraleDeath {
    FVec2 pos;
    PlayerId owner = 0;
    bool hero = false;
};

struct MoraleTickStats {
    std::int32_t routed = 0;   // desbandadas este tick
    std::int32_t rallied = 0;  // rally this tick
    std::int32_t routing = 0;  // en desbandada ahora
};

class MoraleSystem {
public:
    MoraleSystem(std::int32_t width, std::int32_t height, const MoraleParams& params, std::vector<UnitType> units,
                 Fixed hero_aura_radius);

    // hits and deaths: those of this tick's combat. daylight: % of light (100 by day).
    void update(entt::registry& registry, MovementSystem& movement, std::span<const MoraleHit> hits,
                std::span<const MoraleDeath> deaths, std::int32_t daylight, std::uint32_t& next_order_id,
                Tick tick);

    [[nodiscard]] bool enabled() const noexcept { return params_.enabled; }
    [[nodiscard]] const MoraleParams& params() const noexcept { return params_; }
    [[nodiscard]] const MoraleTickStats& last_stats() const noexcept { return stats_; }
    // Accumulated routs per player (statistic, not part of the state).
    [[nodiscard]] std::int32_t routs_of(PlayerId p) const noexcept {
        return p < routs_.size() ? routs_[p] : 0;
    }
    void hash_into(StateHasher& h, const entt::registry& registry) const;

private:
    struct Scratch {
        std::vector<entt::entity> entity;
        std::vector<FVec2> pos;
        std::vector<PlayerId> owner;
        std::vector<std::uint8_t> armed;    // combatant that can hurt troops
        std::vector<std::uint8_t> routing;
        std::vector<std::uint8_t> hero;
        std::vector<std::uint32_t> cell_start;
        std::vector<std::uint32_t> cell_units;
    };

    [[nodiscard]] bool has_morale(const entt::registry& registry, entt::entity e) const;
    void gather(const entt::registry& registry);
    [[nodiscard]] std::size_t cell_of(FVec2 p) const noexcept;
    template <typename Fn>
    void for_each_near(FVec2 center, Fixed radius, Fn&& fn) const;
    // Loss scaled by the type's resolve, the night and a nearby hero.
    [[nodiscard]] std::int32_t scaled_loss(const entt::registry& registry, entt::entity e, std::int32_t loss,
                                           bool hero_near) const;
    void lose(entt::registry& registry, entt::entity e, std::int32_t loss, bool hero_near);
    void apply_events(entt::registry& registry, std::span<const MoraleHit> hits, std::span<const MoraleDeath> deaths);
    void review(entt::registry& registry, MovementSystem& movement, std::uint32_t& next_order_id, Tick tick);
    void rout(entt::registry& registry, MovementSystem& movement, entt::entity e, std::uint32_t& next_order_id,
              Tick tick);
    void flee(entt::registry& registry, MovementSystem& movement, entt::entity e, std::size_t i,
              std::uint32_t& next_order_id, Tick tick);

    std::int32_t width_;
    std::int32_t height_;
    MoraleParams params_;
    std::vector<UnitType> units_;
    Fixed hero_aura_radius_;
    std::int32_t daylight_ = 100;
    Scratch s_;
    std::vector<std::int32_t> index_of_;  // entity -> index in s_ (by id, -1 = not there)
    std::vector<std::int32_t> routs_;
    MoraleTickStats stats_;
};

}  // namespace realms::sim
