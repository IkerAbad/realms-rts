#pragma once

// Economy (M3): players, resource nodes, buildings with construction and production queues,
// and the villager cycle: go to the node, gather, carry to the nearest store, come back.
// All in integers; times in ticks. Nodes and buildings are entities with
// a footprint that blocks tiles in the passability grid.

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include <entt/entity/registry.hpp>

#include "sim/fixed.hpp"
#include "sim/fmath.hpp"
#include "sim/movement.hpp"
#include "sim/tick.hpp"
#include "sim/tile_map.hpp"
#include "sim/units.hpp"

namespace realms::sim {

class StateHasher;

using BuildingTypeId = std::uint8_t;
using NodeTypeId = std::uint8_t;

// Resource node type (data/resources.toml).
struct ResourceNodeType {
    Resource kind = Resource::Food;
    std::int32_t amount = 0;
    std::int32_t size = 1;  // tiles per side
    bool blocks_sight = false;  // trees: block sight (fog of war)
};

// Material of a building. Wood burns until it falls; in stone the fire only
// consumes roof and interior: the building is left burnt (unusable) and standing.
enum class Material : std::uint8_t { Wood, Stone };

// Tipo de edificio (data/buildings.toml).
struct BuildingType {
    Material material = Material::Wood;
    std::int32_t size = 1;         // tiles per side
    Stock cost{};
    std::int32_t build_ticks = 0;  // ticks of a villager's work; n villagers, n times faster
    std::int32_t hp = 0;
    std::int32_t armor_melee = 0;
    std::int32_t armor_pierce = 0;
    ArmorClassId armor_class = 0;
    std::uint8_t accepts = 0;      // store: bit resource_index(r) if it accepts resource r
    std::int32_t population = 0;   // population room it provides when finished
    std::vector<UnitTypeId> trains;
    // To place it, a finished building of each of these types is required.
    std::vector<BuildingTypeId> required;
    // Farm: when finished it becomes a food node of its owner with this
    // amount (0 = not a farm). It runs out and disappears like any node.
    std::int32_t farm_food = 0;
    // Vital (town centre): a player who had one finished loses when they have
    // none finished left; whatever is under construction does not count.
    bool vital = false;
    // Resupplies: nearby own troops restock rations and ammunition here.
    bool supplies = false;
    // Field camp: it does not draw on the player's store but on one of its own, with
    // this capacity, which the convoys fill (0 = not a camp).
    std::int32_t store_capacity = 0;
    // What the convoys try to keep in that store (sum <= store_capacity).
    Stock store_target{};
    // Medical post (beds > 0): beds, nurses it admits, quality of care
    // (% of the base rate) and up to what % of health it heals (an aid post only
    // stabilises; light wounds heal on their own).
    std::int32_t beds = 0;
    std::int32_t nurses = 0;
    std::int32_t care_percent = 0;
    std::int32_t heal_to_percent = 0;
    std::int32_t sight_tiles = 0;  // vista (niebla de guerra)
    // Gate (B4): its tiles let the owner's units through and nobody else.
    bool gate = false;
    // Tower (B4): garrison places (0 = admits none) and height levels it gives to
    // the ranged units inside (added to the terrain advantage, B2).
    std::int32_t garrison = 0;
    std::int32_t garrison_levels = 0;
    // Stretch of wall that can be climbed (B4).
    bool climbable = false;
    // Market (C3): trade happens there and it is the destination of caravans.
    bool market = false;
    // Road (C4): % of speed on it (0 = not a road). It blocks nobody's way
    // and nobody attacks it on their own.
    std::int32_t road_speed_percent = 0;
};

[[nodiscard]] constexpr std::uint8_t resource_bit(Resource r) noexcept {
    return static_cast<std::uint8_t>(1U << resource_index(r));
}

// data/config/engine.toml, section [economy].
struct EconomyParams {
    std::array<std::int32_t, kResourceCount> gather_ticks{};  // ticks por unidad recogida
    Fixed interact_range;                    // clearance between the edge of the unit and that of the object
    std::int32_t retarget_radius_tiles = 0;  // when a node is exhausted, another of the same resource at this distance
    std::int32_t approach_attempts = 0;      // access tiles it tries before changing target
    // Gatherers per footprint tile: a 1x1 tree admits this number; a 2x2
    // mine, four times as many. Those left over go to the nearest accessible node.
    std::int32_t gatherers_per_tile = 0;
    std::int32_t queue_capacity = 0;
    std::int32_t max_population = 0;
    std::int32_t spawn_search_radius = 0;    // rings around the building where what is produced appears
    // Repairing the whole health of a building costs this % of its wood cost.
    std::int32_t repair_cost_percent = 0;
    // Rubble: a building brought down by siege or dismantled leaves, on its plot, a
    // node with this % of the cost of its material (stone or wood), which has to be gathered
    // and carried. What burns leaves nothing usable.
    std::int32_t salvage_percent = 0;
    NodeTypeId rubble_stone = 0;
    NodeTypeId rubble_wood = 0;
    // Breach (F4): what is left of a fallen wall or gate can be crossed (the
    // breach is stormed) and can still be gathered.
    NodeTypeId breach_stone = 0;
    NodeTypeId breach_wood = 0;
    // A hungry villager (no rations) works at this % of their pace.
    std::int32_t hungry_work_percent = 100;
};

// --- Componentes -------------------------------------------------------------------

struct Owner {
    PlayerId player = 0;
};

// Static object: takes up size x size tiles from origin and blocks them.
struct Footprint {
    TileCoord origin;
    std::int32_t size = 1;

    [[nodiscard]] bool contains(TileCoord c) const noexcept {
        return c.x >= origin.x && c.y >= origin.y && c.x < origin.x + size && c.y < origin.y + size;
    }
};

// Central tile of a footprint (the one above and to the left of the centre if even).
[[nodiscard]] inline TileCoord center_of(const Footprint& f) noexcept {
    return {f.origin.x + f.size / 2, f.origin.y + f.size / 2};
}

// Tile of the footprint nearest to c.
[[nodiscard]] inline TileCoord clamp_to(const Footprint& f, TileCoord c) noexcept {
    return {std::clamp(c.x, f.origin.x, f.origin.x + f.size - 1), std::clamp(c.y, f.origin.y, f.origin.y + f.size - 1)};
}

// Squared distance (32.32) from a point to the rectangle of a footprint; 0 inside.
[[nodiscard]] std::int64_t distance_sq_to(const Footprint& f, FVec2 p) noexcept;

struct ResourceNode {
    NodeTypeId type = 0;
    Resource kind = Resource::Food;
    std::int32_t amount = 0;
};

struct Building {
    BuildingTypeId type = 0;
    std::int32_t progress = 0;  // accumulated ticks of work (health goes in Health)
    bool complete = false;
    bool burned = false;        // piedra quemada: no produce, no almacena ni da plazas
    std::int64_t repair_acc = 0;  // fraction of the repair's wood not charged yet
    std::uint32_t spawned = 0;  // units produced: spreads the exit tiles
    TileCoord rally{-1, -1};    // rally point of what it produces (-1: none)

    // Funciona: terminado y no quemado.
    [[nodiscard]] bool working() const noexcept { return complete && !burned; }
};

struct ProductionQueue {
    std::vector<UnitTypeId> items;
    std::int32_t progress = 0;  // ticks of the first in the queue
};

enum class WorkerTask : std::uint8_t { Idle, Gather, Deliver, Build, Demolish, Nurse };

struct Worker {
    WorkerTask task = WorkerTask::Idle;
    entt::entity node = entt::null;      // node it works or will go back to after unloading
    entt::entity building = entt::null;  // store or building under construction
    Resource gather_kind = Resource::Food;
    TileCoord gather_area{-1, -1};       // last node: centre of the search for another (-1: none)
    Resource carry_kind = Resource::Food;
    std::int32_t carried = 0;
    std::int32_t timer = 0;              // ticks gathering the current unit
    std::int32_t attempts = 0;           // access tiles tried without reaching the target
    std::int32_t retargets = 0;          // nodos descartados seguidos por inalcanzables
    std::uint32_t move_order = 0;        // internal movement order in progress (0 = none)
};

// Match statistics of a player (final screen). They only observe: they do not influence
// the future, so they are not part of the hash.
struct PlayerStats {
    Stock gathered{};                 // recursos entregados en almacenes
    std::int32_t units_trained = 0;
    std::int32_t units_lost = 0;      // in combat, of hunger or when a medical post falls
    std::int32_t enemies_killed = 0;
    std::int32_t buildings_lost = 0;  // por asedio, fuego o desmontados
    std::int32_t peak_population = 0;
};

// Blacksmith upgrade (C1): it is researched in a building of type at, paying cost, in
// research_ticks; it first requires the upgrade requires. It adds its attack and armour to all the
// player's units (the ones it has and new ones) of the armour classes of the
// classes bits; the attack, only to those that already had it (arrowheads give no one a cutting edge).
using UpgradeId = std::uint8_t;
struct UpgradeType {
    BuildingTypeId at = 0;
    Stock cost{};
    std::int32_t research_ticks = 1;
    std::optional<UpgradeId> requires_upgrade;
    std::uint32_t classes = 0;  // bit c: applies to armour class c
    std::int32_t attack_melee = 0;
    std::int32_t attack_pierce = 0;
    std::int32_t armor_melee = 0;
    std::int32_t armor_pierce = 0;
};

// What the researched upgrades add to an armour class.
struct UpgradeBonus {
    std::int32_t attack_melee = 0;
    std::int32_t attack_pierce = 0;
    std::int32_t armor_melee = 0;
    std::int32_t armor_pierce = 0;
};

// Research in progress in a building (one at a time).
struct Research {
    UpgradeId upgrade = 0;
    std::int32_t progress = 0;
};

struct PlayerState {
    Stock stock{};
    std::vector<std::uint8_t> researched;  // by UpgradeId: 1 = researched (empty: none)
    std::int32_t population = 0;
    std::int32_t population_cap = 0;
    bool started = false;   // ha tenido alguna unidad o edificio
    bool had_vital = false; // has had some vital building finished
    // Defeat: if it had a vital building, when left with none finished; if it never
    // had one (tests, demo), when left with no units or buildings. It is final, and
    // whatever it has left is removed from the map.
    bool defeated = false;
    PlayerStats stats;
};

struct EconomyTickStats {
    std::int32_t gathered = 0;
    std::int32_t delivered = 0;
    std::int32_t nodes_depleted = 0;
    std::int32_t units_trained = 0;
    std::int32_t approach_moves = 0;
};

// Type catalogues the economy needs (copies: they are small).
struct EconomyCatalog {
    std::vector<UnitType> units;
    std::vector<BuildingType> buildings;
    std::vector<ResourceNodeType> nodes;
    std::vector<UpgradeType> upgrades;
};

class EconomySystem {
public:
    EconomySystem(std::int32_t width, std::int32_t height, const EconomyParams& params, EconomyCatalog catalog,
                  std::int32_t players);

    // Units come already filtered by owner. Move and Stop only cancel the task
    // (movement is applied by MovementSystem); the rest are economy orders.
    void apply(entt::registry& registry, MovementSystem& movement, const Command& command,
               std::span<const entt::entity> units, std::uint32_t& next_order_id, Tick tick);
    void update(entt::registry& registry, MovementSystem& movement, std::uint32_t& next_order_id, Tick tick);

    // Match setup and tests: they are not orders and do not travel over the network.
    entt::entity spawn_unit(entt::registry& registry, PlayerId player, UnitTypeId type, FVec2 pos) const;
    std::optional<entt::entity> place_building(entt::registry& registry, MovementSystem& movement, PlayerId player,
                                               BuildingTypeId type, TileCoord origin, bool complete);
    // Destruction of a building: frees its footprint in the grid and, with rubble, leaves
    // recoverable rubble on its plot (siege, demolition; not fire).
    void remove_building(entt::registry& registry, MovementSystem& movement, entt::entity building,
                         bool rubble = false);
    std::optional<entt::entity> place_node(entt::registry& registry, MovementSystem& movement, NodeTypeId type,
                                           TileCoord origin);
    // Free tile around a footprint, spread by index among those of the first
    // ring that has any (so produced units are not born stacked).
    [[nodiscard]] std::optional<TileCoord> spawn_tile(const PassGrid& grid, const Footprint& f,
                                                      std::uint32_t index) const;

    // Passable terrain, with no objects and no units on it.
    // Tiles where nothing is built even though they can be crossed (fords), one per tile.
    void set_unbuildable(std::vector<std::uint8_t> tiles) { unbuildable_ = std::move(tiles); }
    [[nodiscard]] bool can_place(const entt::registry& registry, const PassGrid& grid, std::int32_t size,
                                 TileCoord origin) const;
    [[nodiscard]] entt::entity occupant(TileCoord c) const noexcept;
    // The player has finished a building of each type that type requires.
    [[nodiscard]] bool meets_requirements(const entt::registry& registry, PlayerId player, BuildingTypeId type) const;
    // Finished, damaged or burnt and with no fire: villagers can repair it.
    [[nodiscard]] static bool needs_repair(const entt::registry& registry, entt::entity building);
    // A node the player can work: ownerless (natural) or theirs (farm).
    [[nodiscard]] static bool can_gather(const entt::registry& registry, entt::entity node, PlayerId player);

    // Population, cap and defeat of each player; update() recomputes it at the start of every
    // tick and then removes from the map whatever the defeated have left.
    void recount_population(const entt::registry& registry);

    [[nodiscard]] std::span<const PlayerState> players() const noexcept { return players_; }
    [[nodiscard]] PlayerState& player_state(PlayerId p) { return players_[p]; }
    // Statistics: a unit of victim dies (at the hands of killer, if any).
    void record_loss(PlayerId victim, std::optional<PlayerId> killer = std::nullopt);
    [[nodiscard]] const EconomyParams& params() const noexcept { return params_; }
    // Campaign season (H2): % of the harvest rate on farms (0: no harvest).
    void set_farm_percent(std::int32_t percent) noexcept { farm_percent_ = percent; }
    [[nodiscard]] const EconomyCatalog& catalog() const noexcept { return catalog_; }
    // Mejoras (C1).
    [[nodiscard]] bool researched(PlayerId p, UpgradeId u) const noexcept;
    // What the upgrades researched by p add to the units of class c.
    [[nodiscard]] UpgradeBonus upgrade_bonus(PlayerId p, ArmorClassId c) const noexcept;
    // Can researching u start now in building b? (owner, type, finished,
    // free, not researched or in progress, requirement met and affordable)
    [[nodiscard]] bool can_research(const entt::registry& registry, PlayerId p, entt::entity b, UpgradeId u) const;
    // Exhausted node (or farm pillaged until empty): off the map.
    void deplete(entt::registry& registry, MovementSystem& movement, entt::entity node);
    [[nodiscard]] const EconomyTickStats& last_stats() const noexcept { return stats_; }

    void hash_into(StateHasher& h, const entt::registry& registry) const;

private:
    enum class Approach : std::uint8_t { InReach, Moving, Failed };

    [[nodiscard]] std::size_t tile_index(TileCoord c) const noexcept {
        return static_cast<std::size_t>(c.y) * static_cast<std::size_t>(width_) + static_cast<std::size_t>(c.x);
    }
    void occupy(MovementSystem& movement, const Footprint& f, entt::entity e, bool block = true);
    void release(MovementSystem& movement, const Footprint& f);

    void update_worker(entt::registry& registry, MovementSystem& movement, entt::entity e,
                       std::uint32_t& next_order_id, Tick tick);
    // Hungry villager that does not work in this tick (hungry_work_percent).
    [[nodiscard]] bool slowed_by_hunger(const entt::registry& registry, entt::entity e, Tick tick) const;
    void step_gather(entt::registry& registry, MovementSystem& movement, entt::entity e, Worker& w,
                     std::uint32_t& next_order_id, Tick tick);
    void step_deliver(entt::registry& registry, MovementSystem& movement, entt::entity e, Worker& w,
                      std::uint32_t& next_order_id, Tick tick);
    void step_build(entt::registry& registry, MovementSystem& movement, entt::entity e, Worker& w,
                    std::uint32_t& next_order_id, Tick tick);
    void step_demolish(entt::registry& registry, MovementSystem& movement, entt::entity e, Worker& w,
                       std::uint32_t& next_order_id, Tick tick);
    // Nurse: goes to the medical post and stays beside it tending it.
    void step_nurse(entt::registry& registry, MovementSystem& movement, entt::entity e, Worker& w,
                    std::uint32_t& next_order_id, Tick tick);
    Approach approach(entt::registry& registry, MovementSystem& movement, entt::entity e, Worker& w,
                      const Footprint& target, std::uint32_t& next_order_id, Tick tick);
    void start_gather(Worker& w, entt::entity node, const Footprint& f, Resource kind) const;
    [[nodiscard]] bool has_room(const entt::registry& registry, entt::entity node) const;
    [[nodiscard]] std::optional<entt::entity> find_node_near(const entt::registry& registry, const PassGrid& grid,
                                                             PlayerId player, Resource kind, TileCoord center,
                                                             std::uint32_t component, entt::entity exclude) const;
    [[nodiscard]] std::optional<entt::entity> nearest_dropoff(const entt::registry& registry, PlayerId player,
                                                              Resource kind, TileCoord from) const;
    void update_production(entt::registry& registry, const MovementSystem& movement);
    void update_research(entt::registry& registry);
    void retire_defeated(entt::registry& registry, MovementSystem& movement);
    void repair(entt::registry& registry, entt::entity building, Building& b, const BuildingType& bt);
    // Finished farm: it also becomes a food node of its owner.
    static void start_farm(entt::registry& registry, entt::entity building, const BuildingType& bt);

    std::int32_t width_;
    std::int32_t height_;
    EconomyParams params_;
    std::int32_t farm_percent_ = 100;  // H2: season (100: no effect)
    EconomyCatalog catalog_;
    std::vector<PlayerState> players_;
    std::vector<entt::entity> occupant_;  // tile -> static object occupying it
    std::vector<std::uint8_t> unbuildable_;  // tile -> 1 if nothing is built on it (fords)
    std::vector<entt::entity> scratch_;
    EconomyTickStats stats_;
};

}  // namespace realms::sim
