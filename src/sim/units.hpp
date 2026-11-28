#pragma once

// Unit components and orders. All in Fixed/integers.

#include <array>
#include <cstdint>
#include <vector>

#include <entt/entity/entity.hpp>

#include "sim/fixed.hpp"
#include "sim/fmath.hpp"
#include "sim/path/hpa.hpp"
#include "sim/tick.hpp"
#include "sim/tile_map.hpp"

namespace realms::sim {

inline constexpr std::int32_t kPercent = 100;

using UnitTypeId = std::uint8_t;
using PlayerId = std::uint8_t;

// Resources: the index in Stock is the enum value.
enum class Resource : std::uint8_t { Food, Wood, Stone, Gold, Iron };
inline constexpr std::size_t kResourceCount = 5;
using Stock = std::array<std::int32_t, kResourceCount>;

[[nodiscard]] constexpr std::size_t resource_index(Resource r) noexcept { return static_cast<std::size_t>(r); }

// Armour classes (data/units.toml, "classes"): the target of a blow belongs to
// one and the attacker may have extra damage against it.
using ArmorClassId = std::uint8_t;
inline constexpr std::size_t kMaxArmorClasses = 16;

// Combat (M4). Per-blow formula, in the style of the genre:
//   max(1, max(0, melee - melee_armour) + max(0, pierce - pierce_armour)
//          + bonus[target class])
struct CombatStats {
    std::int32_t hp = 1;
    std::int32_t attack_melee = 0;
    std::int32_t attack_pierce = 0;
    std::int32_t armor_melee = 0;
    std::int32_t armor_pierce = 0;
    ArmorClassId armor_class = 0;
    std::array<std::int32_t, kMaxArmorClasses> bonus{};  // extra damage by target class
    Fixed range;               // tiles between the edges of attacker and target
    std::int32_t reload_ticks = 1;
    std::int32_t sight_tiles = 0;  // radius of automatic target acquisition
    Fixed projectile_speed;    // casillas por tick; 0 = cuerpo a cuerpo
    bool auto_attack = true;   // looks for targets on its own; villagers do not
    // Buildings. Without siege weapons they take no damage: the blow of any other
    // unit (torch, fire arrow) fans a fire in them by this amount.
    std::int32_t ignite = 0;
    std::int32_t extinguish = 0;  // fire removed per tick when putting it out (buckets, blankets, earth)
    bool siege = false;           // siege weapon: its blow damages buildings
    bool buildings_only = false;  // solo ataca edificios (ariete)
    // Sapper: against stone, a mine under the foundations (its attack ignores armour);
    // against wood, like anyone else, it sets it on fire.
    bool undermine = false;
};

// Sustenance of a unit type (data/units.toml). An army does not live on air: each
// unit carries rations (and fodder, cavalry) that it uses up over time, and
// ranged units, ammunition they use when shooting. They are restocked next to an own building
// that resupplies (SupplySystem), paid from the player's store.
struct SupplyStats {
    std::int32_t rations = 0;       // rations it carries (0 = needs no rations)
    std::int32_t ration_ticks = 1;  // ticks a ration lasts
    bool starves = false;           // without rations it ends up losing health (villagers do not)
    std::int32_t ammo = 0;          // shots it carries (0 = uses no ammunition)
    std::int32_t ammo_bundle = 1;   // shots restocked at once
    Stock ammo_cost{};              // cost of each restock
};

// Parameters of a unit type (data/units.toml).
struct UnitType {
    Fixed radius;  // casillas
    Fixed speed;   // tiles per tick
    Stock cost{};
    std::int32_t train_ticks = 0;
    std::int32_t population = 1;  // population room it takes
    // Villager: gathers resources and builds. carry_capacity = units it carries.
    bool worker = false;
    std::int32_t carry_capacity = 0;
    CombatStats combat;
    SupplyStats supply;
    // Baggage (pack mule, cart): carries supplies for the troops; 0 = not baggage.
    std::int32_t convoy_capacity = 0;
    // It can be healed at a medical post and its light wounds heal on their own (people;
    // not animals or engines).
    bool treatable = false;
    // Skill tending the wounded (% of a nurse's care; 0 = cannot): the
    // villager, 100; the barber-surgeon, more.
    std::int32_t care_skill = 0;
    // Resolve (B1): % of morale it withstands; losses are scaled by 100 / resolve.
    // 0 = no morale (villagers, baggage, engines): it neither routs nor counts as a troop.
    std::int32_t morale_resolve = 0;
    // Terrain (B2): % of its speed off flat ground (on terrain with speed_percent < 100),
    // on top of what the terrain already takes away: the cart gets stuck (50); the rest, 100.
    std::int32_t rough_speed_percent = 100;
    // Charge: % of attack of the first blow after a run-up, only on terrain that
    // allows it (firm flat ground). 100 = no charge.
    std::int32_t charge_percent = 100;
    // Fatigue (B3): stamina; tiredness builds up at 100 / stamina of the base rate.
    // 0 = does not tire (villagers, baggage, engines).
    std::int32_t stamina = 0;
    // Ladders (B4): can take a wall with ladders (foot infantry).
    bool climbs = false;
};

// Medical staff who are not villagers (surgeon) tending a medical post (the
// villagers use their nurse task).
struct Carer {
    entt::entity post = entt::null;
    std::uint32_t move_order = 0;
    std::int32_t approaches = 0;  // arrivals without reaching it (on the second, it gives up)
};

// Wounded at a medical post. Until admitted (there is a bed and it is within reach) it goes towards
// it; admitted, it is out of action and without belongings, it can be attacked and dies if the
// post falls. It is healed by time and by nurses.
struct Patient {
    entt::entity post = entt::null;
    bool admitted = false;
    std::int32_t heal_acc = 0;      // thousandths of health healed not yet added
    std::int32_t ration_timer = 0;  // ticks since its last ration (eats like a villager)
    bool fed = true;                // could it eat its last ration?
    std::uint32_t move_order = 0;   // own movement towards the post (0 = none)
    std::int32_t approaches = 0;    // arrivals without reaching it (on the second, it gives up)
};

// Just discharged (or taken out of the post): it does not attack until it regroups and arms.
struct Reorganizing {
    std::int32_t ticks_left = 0;
};

// Morale of a combat unit (B1), from 0 to kFullMorale.
struct Morale {
    std::int32_t value = 0;
};

// Routing: it flees, does not fight and does not obey until it rallies.
struct Routing {
    std::uint32_t flee_order = 0;  // its flight movement in progress (0 = none)
    Tick next_flee = 0;            // when it chooses again where to flee
};

// Last tick it took damage (light wounds only heal when calm).
struct Hurt {
    Tick tick = 0;
};

// Rations and ammunition a unit carries. Hungry: with no rations.
struct Supply {
    std::int32_t rations = 0;
    std::int32_t ration_timer = 0;  // ticks used of the current ration
    std::int32_t hungry_ticks = 0;  // ticks seguidos sin raciones
    std::int32_t ammo = 0;

    [[nodiscard]] bool hungry() const noexcept { return rations <= 0; }
};

// Disease in camp (H3, sim/disease.hpp). Only exposed units carry it.
struct Sickness {
    std::int32_t exposure = 0;    // accumulated ticks of crowded camp (they fall without one)
    std::int32_t sick_ticks = 0;  // > 0: sick; ticks it has left
    std::int32_t hp_timer = 0;    // ticks since the last health lost

    [[nodiscard]] bool sick() const noexcept { return sick_ticks > 0; }
};

// Partial work spread evenly: with percent = 50, every other tick;
// with 25, one in four. Deterministic and stateless.
[[nodiscard]] constexpr bool works_this_tick(Tick tick, std::int32_t percent) noexcept {
    const auto p = static_cast<std::int64_t>(percent);
    const auto t = static_cast<std::int64_t>(tick);
    return (t + 1) * p / kPercent != t * p / kPercent;
}

// Position in tiles: (1.5, 2.5) is the centre of tile (1, 2).
struct Position {
    Fixed x;
    Fixed y;
};

// Tile containing a point.
[[nodiscard]] inline TileCoord tile_of(FVec2 p) noexcept {
    return {p.x.floor_to_int(), p.y.floor_to_int()};
}
[[nodiscard]] inline TileCoord tile_of(const Position& p) noexcept {
    return {p.x.floor_to_int(), p.y.floor_to_int()};
}

// Health of units and buildings. max_hp grows with the level (units) and the health of a
// building under construction grows with progress.
struct Health {
    std::int32_t hp = 0;
    std::int32_t max_hp = 0;
};

enum class Stance : std::uint8_t { Aggressive, HoldGround };

// SetStance with these kinds changes the marching pace (B3), not the stance.
inline constexpr std::uint8_t kPaceNormal = 16;
inline constexpr std::uint8_t kPaceForced = 17;

// Tiredness of a unit (B3), from 0 (fresh) to kFullFatigue (exhausted).
inline constexpr std::int32_t kFullFatigue = 100'000;
struct Fatigue {
    std::int32_t value = 0;
    bool forced = false;  // marcha a paso forzado
    // Derived from value and forced (set by FatigueSystem; not part of the hash):
    std::int32_t speed_percent = 100;   // of its speed
    std::int32_t attack_percent = 100;  // of its attack
};

// Combat state of a unit (M4).
struct Combatant {
    entt::entity target = entt::null;
    bool explicit_target = false;  // attack ordered by the player (the target is not changed)
    bool attack_move = false;      // ataque-movimiento hacia move_dest
    Stance stance = Stance::Aggressive;
    TileCoord move_dest;
    std::int32_t cooldown = 0;     // ticks until the next blow
    std::uint32_t chase_order = 0; // internal chase movement order (0 = none)
    TileCoord chase_tile;          // target's tile when the chase was requested
    std::int32_t chase_failures = 0;  // chases finished without reaching a still target
    std::int32_t xp = 0;
    std::int32_t level = 0;
    std::int32_t hero_name = -1;   // index in the list of names; -1 = not a hero
    std::int32_t run_ticks = 0;    // consecutive ticks on the move (run-up for the charge)
};

struct Velocity {
    FVec2 v;  // tiles per tick
};

struct Unit {
    UnitTypeId type = 0;
    Fixed radius;
    Fixed speed;
    std::int32_t rough_speed_percent = 100;  // of the type (UnitType)
};

// Movement order in progress.
struct MoveGoal {
    TileCoord tile;
    FVec2 point;               // centre of the destination tile
    std::uint32_t order_id = 0;  // units of the same order arrive "in a chain"
    std::int32_t flow_field = -1;  // index in the field cache, or -1 if it goes by HPA*
    std::int32_t stuck_ticks = 0;  // consecutive ticks advancing at less than 1/4 of its speed
    std::int32_t passing_ticks = 0;  // ticks it has left passing through its own units (jam)
    std::int32_t group_size = 1;   // units that received the same order and destination
    bool arrived = false;
};

// Individual path (HPA*): waypoints and the refined stretch in progress.
struct PathFollow {
    std::vector<TileCoord> waypoints;
    std::uint32_t next_waypoint = 0;
    std::vector<TileCoord> segment;
    std::uint32_t next_tile = 0;
    bool waiting = true;  // waiting for the planner to assign it a path
};

enum class CommandType : std::uint8_t {
    Move,         // units -> target
    Stop,         // units
    Gather,       // units -> object (nodo de recurso)
    Build,        // units -> object (edificio propio: construir, reparar o descargar)
    Place,        // place the building of type kind with origin target; units build it
    Train,        // queue a unit of type kind in building object
    CancelTrain,  // remove the last one from object's queue, with a full refund
    Attack,       // units -> object (unidad o edificio enemigo)
    AttackMove,   // units -> target, attacking the enemies they find on the way
    SetStance,    // units adoptan la postura kind (sim::Stance)
    Extinguish,   // units -> object (edificio propio en llamas): apagarlo
    Demolish,     // units -> object (edificio propio): desmontarlo; deja escombros recuperables
    // units (pack mules, carts) -> object: to a camp, a convoy route (load at
    // home, unload there, repeat); to another building that resupplies, load and stay.
    Convoy,
    // units (wounded) -> object (own medical post): be admitted to be healed.
    Treat,
    // units (villagers, surgeons) -> object (own medical post): tend it.
    Tend,
    // object (own building that produces) -> target: rally point of what it
    // produces (kind = kClearRally: remove it).
    SetRally,
    // units -> object (own tower): garrison it (B4). With kind = kUngarrison and no
    // units: empty tower object.
    Garrison,
    // units -> object (tramo de muro enemigo): escalarlo (B4).
    Climb,
    // object (own building): research upgrade kind (C1). CancelTrain cancels it.
    Research,
    // object (own market): buy or sell a lot of resource kind (C3).
    Trade,
    // units (bagaje) -> object (mercado propio): ruta de caravana (C3).
    TradeRoute,
    // The player passes to the AI with profile kind (E2: whoever disconnects from a networked
    // match). Only the network session generates it, never a player.
    AiTakeover,
    Count,        // number of types (not an order)
};

inline constexpr std::uint32_t kNoObject = 0xFFFF'FFFFU;
// Move with this kind is queued after the movement in progress (waypoint, Shift).
inline constexpr std::uint8_t kQueueMove = 1;
// SetRally with this kind removes the rally point.
inline constexpr std::uint8_t kClearRally = 1;
// Garrison with this kind empties the tower.
inline constexpr std::uint8_t kUngarrison = 1;

// Pending waypoints: on reaching the current destination, it goes to the next one. It also
// takes what has just been produced to the rally point.
struct Waypoints {
    std::vector<TileCoord> pending;
};

// Order of a player, applied at the start of the given tick. It is the unit of
// replays (M5) and of lockstep synchronisation (M8). An order on entities
// that are not the player's is ignored.
struct Command {
    Tick tick = 0;
    PlayerId player = 0;
    CommandType type = CommandType::Move;
    std::vector<std::uint32_t> units;  // ids de entidad
    TileCoord target;
    std::uint32_t object = kNoObject;  // nodo o edificio
    std::uint8_t kind = 0;              // building type (Place), unit type (Train) or stance
};

// Movement parameters (data/config/engine.toml, section [movement]).
struct MovementParams {
    HpaParams hpa;
    // Budget of grid nodes expanded per tick for the planner. It is measured
    // in nodes, not in time: the split across ticks is identical on every machine.
    std::int32_t path_node_budget_per_tick = 0;
    // An order to this number of units or more uses a shared flow field.
    std::int32_t flow_field_min_group = 0;
    std::int32_t flow_field_cache_size = 0;
    // Radius within which alternative destinations are searched if the requested one is not reachable.
    std::int32_t retarget_radius_tiles = 0;

    // Local avoidance (sampled RVO).
    Fixed neighbor_radius;  // casillas
    std::int32_t max_neighbors = 0;
    std::int32_t time_horizon_ticks = 0;
    std::int32_t preference_weight = 0;  // penalises straying from the desired velocity
    std::int32_t collision_weight = 0;   // penalises the imminent collision

    // Jam: a unit that has been almost stopped for these ticks arrives if it has nearby an
    // already arrived comrade of its order; with four times as many, it arrives anyway (gives up).
    std::int32_t stuck_arrive_ticks = 0;
    // Head-on jam (two columns crossing on a one-tile bridge): after
    // these ticks almost stopped and far from the destination, the unit passes through, for
    // pass_friends_ticks, those of its owner coming the opposite way. Only
    // head-on and not fighting: a standing guard or a front line is not passed through.
    std::int32_t pass_friends_after_ticks = 0;
    std::int32_t pass_friends_ticks = 0;  // 0 = nunca
    // A sick unit (H3, data: [disease]) marches at this %.
    std::int32_t sick_speed_percent = 100;

    Fixed arrive_radius;     // tiles: at this distance from the destination it counts as arrived
    Fixed waypoint_radius;   // tiles: at this distance from a tile of the stretch it moves on to the next

    // Terrain (B2): % of speed by terrain type (empty = everything at 100 %).
    std::vector<std::int32_t> speed_percent_by_terrain;
};

}  // namespace realms::sim
