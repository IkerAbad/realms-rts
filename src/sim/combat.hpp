#pragma once

// Combat (M4): targets, chasing, melee blows, projectiles that fly
// towards where the target was when shot (a moving unit can dodge them),
// per-unit experience with levels, and heroes with an aura.
//
// Determinism: all the damage of a tick is computed on the state at the start of the
// tick, accumulated and applied at once (Jacobi); deaths, at the end. Two equal units
// that strike each other at the same time die at the same time, regardless of iteration order.

#include <cstdint>
#include <span>
#include <vector>

#include <entt/entity/registry.hpp>

#include "sim/economy.hpp"
#include "sim/fire.hpp"
#include "sim/fixed.hpp"
#include "sim/fmath.hpp"
#include "sim/morale.hpp"
#include "sim/movement.hpp"
#include "sim/tick.hpp"
#include "sim/tile_map.hpp"
#include "sim/units.hpp"
#include "sim/vision.hpp"

namespace realms::sim {

class StateHasher;

// Damage of one blow: max(1, max(0, melee - armour) + max(0, pierce - armour) +
// bonus against the target's class). percent scales the attack (level and aura).
[[nodiscard]] std::int32_t hit_damage(const CombatStats& attacker, std::int32_t percent, std::int32_t armor_melee,
                                      std::int32_t armor_pierce, ArmorClassId armor_class) noexcept;

// Target classes for automatic acquisition (engine.toml, combat.target_priority).
enum class TargetClass : std::uint8_t {
    AttackingMe,  // armed unit targeting whoever is searching (self-preservation)
    Armed,        // can hurt troops
    Siege,        // siege engine (only attacks buildings)
    Carrier,      // bagaje
    Worker,       // aldeano
    Other,
};

// Terrain in combat (B2): engine.toml [terrain] and, per type, terrain.toml.
//   - Height: the higher ranged unit reaches further and hurts more; uphill, less.
//     In melee, fighting uphill tires and takes away; downhill adds.
//   - Forest: covers from arrows (arrow_cover_percent of the target's terrain).
//   - Charge: after charge_run_ticks on the move, the first melee blow of a
//     type with charge_percent > 100 is worth that %, if both stand on terrain that allows it.
struct TerrainCombatParams {
    bool enabled = false;
    Fixed range_per_level;                 // range per level of height advantage
    std::int32_t max_levels = 0;           // the height difference that counts, at most
    std::int32_t ranged_percent_per_level = 0;
    std::int32_t melee_percent_per_level = 0;
    std::int32_t charge_run_ticks = 1;
    std::vector<std::int32_t> arrow_cover_percent_by_terrain;  // by TerrainId
    std::vector<std::uint8_t> charge_by_terrain;               // by TerrainId
};

// Range of a ranged unit with levels levels of height advantage (negative:
// uphill). It does not go below half the base range.
[[nodiscard]] Fixed slope_range(Fixed range, Fixed per_level, std::int32_t levels) noexcept;
// Attack in % with levels levels of advantage, at per_level % per level.
[[nodiscard]] std::int32_t slope_percent(std::int32_t percent, std::int32_t per_level, std::int32_t levels) noexcept;

// data/config/engine.toml, section [combat].
struct CombatParams {
    // Each unit looks for a target every so many ticks (spread by id): cost per tick
    // proportional to units / interval, not to all of them.
    std::int32_t acquire_interval_ticks = 1;
    // The chase is recomputed if the target moved at least this far.
    std::int32_t repath_tiles = 1;
    // Chases that may end without reaching a still target before giving up.
    std::int32_t chase_attempts = 1;
    // Extra reach against buildings: whoever reaches a tile next to the
    // footprint stops near its centre, up to ~0.75 tiles from the edge.
    Fixed building_reach;
    Fixed projectile_hit_radius;  // margin over the target's radius when the projectile lands
    std::int32_t xp_kill_bonus = 0;
    std::vector<std::int32_t> level_thresholds;  // experience for level i + 1; the last one = hero
    std::int32_t hp_percent_per_level = 0;
    std::int32_t attack_percent_per_level = 0;
    std::int32_t armor_every_levels = 0;  // +1 armour every so many levels (0 = never)
    Fixed hero_aura_radius;               // casillas
    std::int32_t hero_aura_attack_percent = 0;
    std::int32_t hero_name_count = 0;     // available names (the text, in the presentation)
    // Order of preference when choosing a target alone: first the class that comes earlier in the
    // list and, within it, the nearest. Unlisted ones, at the end. Empty: only
    // the distance.
    std::vector<TargetClass> target_priority;
    // A hungry unit (no rations) attacks at this % (data: [supply]).
    std::int32_t hungry_attack_percent = 100;
    // A sick unit (H3, data: [disease]) attacks at this %.
    std::int32_t sick_attack_percent = 100;
    TerrainCombatParams terrain;
    // Climbing a wall (B4: [climb]): the damage it takes, at this %.
    std::int32_t climb_exposed_percent = 100;
    // Armour class of cavalry (B5: the square resists it).
    ArmorClassId cavalry_class = 0;
};

// Projectile in flight: an entity of its own, without Unit (movement does not see it).
struct Projectile {
    FVec2 pos;
    FVec2 dest;
    Fixed speed;
    entt::entity attacker = entt::null;
    entt::entity intended = entt::null;
    PlayerId owner = 0;
    UnitTypeId attacker_type = 0;
    std::int32_t attack_percent = 100;  // level and aura of the shooter when firing
};

struct CombatTickStats {
    std::int32_t melee_hits = 0;
    std::int32_t projectiles_fired = 0;
    std::int32_t projectiles_hit = 0;
    std::int32_t projectiles_missed = 0;
    std::int32_t kills = 0;
    std::int32_t acquisitions = 0;
};

class CombatSystem {
public:
    // map: heights and terrains for terrain in combat (B2); it must outlive the system.
    CombatSystem(const TileMap& map, const CombatParams& params, std::vector<UnitType> units,
                 std::vector<BuildingType> buildings);

    // Attack, AttackMove and SetStance; any other order on units cancels their target.
    void apply(entt::registry& registry, MovementSystem& movement, const Command& command,
               std::span<const entt::entity> units, std::uint32_t& next_order_id, Tick tick);
    // Blows of non-siege units against buildings take no health from them:
    // they fan a fire in them (fire.add_heat).
    // vision: nobody chooses on their own a target their player does not see (null = sees everything).
    void update(entt::registry& registry, MovementSystem& movement, EconomySystem& economy, FireSystem& fire,
                std::uint32_t& next_order_id, Tick tick, const VisionSystem* vision = nullptr);

    // Damage of one blow of a unit (type and attack percentage) on a target.
    // With the blacksmith upgrades (C1) of the attacker (attacker_owner) and of the target.
    [[nodiscard]] std::int32_t damage(UnitTypeId attacker_type, PlayerId attacker_owner, std::int32_t attack_percent,
                                      const entt::registry& registry, entt::entity target) const;
    [[nodiscard]] std::int32_t attack_percent(const Combatant& c, bool aura) const noexcept;
    // With hunger: the effective attack of unit e in this tick.
    [[nodiscard]] std::int32_t attack_percent(const entt::registry& registry, entt::entity e, const Combatant& c,
                                              bool aura) const noexcept;
    // A ranged unit that uses ammunition and has none left.
    [[nodiscard]] bool out_of_ammo(const entt::registry& registry, entt::entity e) const noexcept;
    [[nodiscard]] const CombatParams& params() const noexcept { return params_; }
    [[nodiscard]] const CombatTickStats& last_stats() const noexcept { return stats_; }
    // Blows to units and kills this tick, for morale.
    [[nodiscard]] std::span<const MoraleHit> morale_hits() const noexcept { return morale_hits_; }
    [[nodiscard]] std::span<const MoraleDeath> morale_deaths() const noexcept { return morale_deaths_; }
    // For the presentation (sound, F2): where each blow of this tick landed and what was
    // shot. Not part of the hash: rebuilt every tick.
    struct Struck {
        FVec2 pos;
        UnitTypeId attacker_type = 0;
        bool building = false;
    };
    [[nodiscard]] std::span<const Struck> struck() const noexcept { return struck_; }
    [[nodiscard]] std::span<const Projectile> new_projectiles() const noexcept { return new_projectiles_; }

    void hash_into(StateHasher& h, const entt::registry& registry) const;

private:
    struct Hit {
        entt::entity target;
        entt::entity attacker;
        std::int32_t amount;
        UnitTypeId attacker_type = 0;  // for formations: cavalry, projectile
    };

    // Spatial grid of the tick's units (counting sort), dense index.
    struct Scratch {
        std::vector<entt::entity> entity;
        std::vector<FVec2> pos;
        std::vector<Fixed> radius;
        std::vector<PlayerId> owner;
        std::vector<std::uint8_t> aura;
        std::vector<TargetClass> klass;   // class as a target (regardless of whom it attacks)
        std::vector<entt::entity> aiming; // whom it is targeting (null: nobody)
        std::vector<std::uint8_t> shielded;  // inside a tower: it cannot be attacked
        std::vector<std::uint32_t> cell_start;
        std::vector<std::uint32_t> cell_units;
    };

    void gather(const entt::registry& registry);
    [[nodiscard]] std::size_t cell_of(FVec2 p) const noexcept;
    template <typename Fn>
    void for_each_near(FVec2 center, Fixed radius, Fn&& fn) const;
    void mark_auras(const entt::registry& registry);
    [[nodiscard]] bool is_enemy_target(const entt::registry& registry, entt::entity target, PlayerId me) const;
    [[nodiscard]] entt::entity acquire(const entt::registry& registry, std::size_t i, Fixed sight) const;
    // Position of the class in combat.target_priority (lower = earlier).
    [[nodiscard]] std::size_t priority_of(TargetClass k) const noexcept;
    // With no enemy units in sight: the nearest enemy building within it.
    [[nodiscard]] entt::entity acquire_building(const entt::registry& registry, const EconomySystem& economy,
                                                std::size_t i, std::int32_t sight_tiles) const;
    [[nodiscard]] bool in_range(const entt::registry& registry, FVec2 pos, Fixed radius, Fixed range,
                                entt::entity target) const;
    [[nodiscard]] FVec2 aim_point(const entt::registry& registry, entt::entity target) const;
    void clear_target(entt::registry& registry, MovementSystem& movement, entt::entity e, Combatant& c,
                      std::uint32_t& next_order_id, Tick tick) const;
    void update_projectiles(entt::registry& registry, const EconomySystem& economy, FireSystem& fire);
    // Blow of a unit of type attacker_type: damage (units, or buildings if it is
    // siege) or fire (buildings, everyone else).
    void strike(const entt::registry& registry, FireSystem& fire, entt::entity target, entt::entity attacker,
                UnitTypeId attacker_type, PlayerId attacker_owner, std::int32_t percent);
    // It can do something against this building: damage it (siege) or set it on fire.
    [[nodiscard]] bool can_harm_building(const entt::registry& registry, UnitTypeId attacker_type,
                                         entt::entity building) const;
    void apply_hits(entt::registry& registry, MovementSystem& movement, EconomySystem& economy, Tick tick);
    void level_up(entt::registry& registry, entt::entity e, Combatant& c);
    // B2: levels of height advantage (signed, clamped) of point a over the target.
    [[nodiscard]] std::int32_t slope_levels(const entt::registry& registry, FVec2 a, entt::entity target) const;
    [[nodiscard]] TerrainId terrain_at(FVec2 p) const noexcept;
    [[nodiscard]] bool charge_ground(TerrainId t) const noexcept;  // firm flat ground: a charge is possible
    [[nodiscard]] bool stops_charge(const entt::registry& registry, entt::entity target) const;
    [[nodiscard]] Fixed effective_range(const CombatStats& st, std::int32_t levels) const noexcept;

    const TileMap* map_;
    std::int32_t width_;
    std::int32_t height_;
    CombatParams params_;
    std::vector<UnitType> units_;
    std::vector<BuildingType> buildings_;
    std::int32_t heroes_made_ = 0;
    Scratch s_;
    std::vector<Hit> hits_;
    std::vector<Projectile> new_projectiles_;
    std::vector<entt::entity> scratch_;
    std::vector<MoraleHit> morale_hits_;
    std::vector<MoraleDeath> morale_deaths_;
    std::vector<Struck> struck_;
    const VisionSystem* vision_ = nullptr;  // of the current tick
    const EconomySystem* economy_ = nullptr;  // of the current tick (blacksmith upgrades)
    CombatTickStats stats_;
};

}  // namespace realms::sim
