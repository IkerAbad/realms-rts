#pragma once

// Basic AI (early M7). It lives inside the simulation: it is deterministic, runs
// the same on every machine and its orders do not have to be sent over the network. It only READS the
// state and issues the same orders as a human player; it gets no resources or
// advantages. Future difficulty will come from playing better, never from cheating.

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

#include <entt/entity/registry.hpp>

#include "sim/economy.hpp"
#include "sim/path/grid.hpp"
#include "sim/supply.hpp"
#include "sim/vision.hpp"
#include "sim/tick.hpp"
#include "sim/units.hpp"

namespace realms::sim {

class MarketSystem;

class StateHasher;

// Behaviour modules. An AI profile is the ordered list of the ones it uses: the
// difficulty comes from which modules play and how well they think, never from economic
// advantages (no profile parameter touches the economy or the rules).
enum class AiBehavior : std::uint8_t {
    Defend,     // the idle army goes out after enemies near the base; the villagers flee
    Villagers,  // villagers up to the target
    Houses,     // a house before running out of room
    Barracks,   // barracks once there is a certain number of villagers
    Farms,      // granjas cuando no queda comida natural cerca
    Dropoffs,   // stores next to distant resources that are already worked
    Builders,   // obras sin constructores suficientes
    Gather,     // idle villagers to the resource with the largest shortfall
    Army,       // the barracks trains in a cycle
    Attack,     // oleadas crecientes en ataque-movimiento
    // Modules that think better ("normal" profile).
    ArmyCounter,     // trains the type that does best against the known enemy army
    AttackStrength,  // attacks when its strength exceeds the enemy's; retreats if it is losing the battle
    FocusFire,       // in combat, each unit finishes off the armed enemy it can kill soonest
    Workshop,        // siege workshop once it has barracks
    Extinguish,      // villagers to put out the fires in their buildings
    Raid,            // rider raids to burn undefended enemy wooden buildings
    Resupply,        // troops short of rations or ammunition go back to resupply
    Logistics,       // forward camp on the way to the target, supplied by convoys
    Explore,         // with fog of war: an explorer covers the unexplored
    Assault,         // against a closed enclosure: a breach in the nearest wall (engines, ladders, fire)
    Medicine,        // medical post, nurses, surgeons and the wounded to the post
    Ambush,          // with fog: ranged units hidden in the forest, on the enemy's way
    Towers,          // towers towards the enemy; if the base is attacked, they garrison them
    Tactics,         // formations depending on the situation and forced march to come back and defend
    Forge,           // blacksmith and upgrades for its army
    Market,          // market: sells what is spare and buys what is lacking with the idle gold
    Count,
};

// AI profile: strategy and thresholds (data/config/engine.toml, [[ai.profile]]).
struct AiProfile {
    std::vector<AiBehavior> behaviors;       // in execution order
    std::int32_t villager_target = 0;
    std::array<std::int32_t, kResourceCount> gather_percent{};  // split of villagers by resource
    std::int32_t house_margin = 0;           // builds a house when it has this much room left or less
    std::int32_t barracks_at_villagers = 0;
    std::int32_t dropoff_distance_tiles = 0; // a new store if the resource is further than this
    std::int32_t dropoff_min_gatherers = 0;  // ... and at least this many villagers work it
    std::int32_t builders = 1;               // villagers it sends to each construction
    std::int32_t gatherers_per_farm = 1;     // granjas deseadas = recolectores de comida deseados / esto
    std::int32_t build_gap_tiles = 0;        // free tiles around its buildings
    std::int32_t build_search_radius_tiles = 0;
    std::int32_t first_wave = 0;             // size of the first attack
    std::int32_t wave_growth = 0;            // each wave, this many more units
    std::int32_t defend_radius_tiles = 0;    // enemies at this distance from its base: defence
    std::int32_t flee_enemy_tiles = 0;       // a villager with an enemy this close flees to the base...
    std::int32_t safe_base_tiles = 0;        // ... unless it is already this close to it
    std::int32_t barracks_queue = 1;         // units in the queue it keeps in the barracks
    std::int32_t villager_queue = 1;         // villagers in the queue it keeps in the town centre
    // attack_in_force: attacks if its total strength is at least attack_ratio_percent % of the
    // known enemy's and it has min_attack_army idle units; retreats if, within a
    // radius of engage_radius_tiles around its army on campaign, its strength falls
    // below retreat_ratio_percent % of the enemy's (hysteresis: it does not oscillate).
    std::int32_t attack_ratio_percent = 0;
    std::int32_t retreat_ratio_percent = 0;
    std::int32_t min_attack_army = 0;
    std::int32_t engage_radius_tiles = 0;
    std::int32_t extinguishers_per_fire = 0;  // extinguish: villagers per burning building
    // counter_army: with fewer villagers than this it only trains if its army is
    // weaker than the known enemy (economy first, without being left defenceless).
    std::int32_t army_min_villagers = 0;
    // ... except with fog: what is not seen is not necessarily absent; it keeps at least
    // fog_guard_army troops even if it has not seen any enemy army.
    std::int32_t fog_guard_army = 0;
    // set_fire: groups of raid_group units of type raid_unit against wooden
    // buildings with no armed enemies within raid_safe_radius_tiles.
    std::optional<UnitTypeId> raid_unit;
    std::int32_t raid_group = 0;
    std::int32_t raid_safe_radius_tiles = 0;
    // Pillage (C2): an enemy farm with armed enemies at this distance is not pillaged.
    std::int32_t pillage_guard_tiles = 0;
    // Medical (D1): medical post with this army or more; the wounded below this %
    // of health to the post (those not fighting); up to this many surgeons.
    std::int32_t medical_min_army = 0;
    std::int32_t wounded_percent = 0;
    std::int32_t surgeons = 0;
    // War with fog (D2). At night it attacks with this advantage (0 = as by day). With the
    // enemy located, the explorers keep watching at patrol_radius_tiles from their
    // base (0 = they become troops again). Ambush: ambush_size ranged units in a forest
    // clearing with at least ambush_min_trees trees within ambush_wood_tiles, searched for within
    // ambush_search_tiles of the point ambush_distance_tiles from the base on the enemy's
    // way. Towers: up to `towers`, tower_offset_tiles from the base towards the enemy.
    std::int32_t night_attack_ratio_percent = 0;
    std::int32_t patrol_radius_tiles = 0;
    std::int32_t ambush_size = 0;
    std::int32_t ambush_distance_tiles = 0;
    std::int32_t ambush_min_trees = 0;
    std::int32_t ambush_wood_tiles = 0;
    std::int32_t ambush_search_tiles = 0;
    std::int32_t towers = 0;
    std::int32_t tower_offset_tiles = 0;
    // Morale and formations (D3): it retreats if the average morale of the army on campaign falls
    // below retreat_morale (thousandths; 0 = morale is ignored). It forms up formation_engage_tiles
    // from an armed enemy. Blacksmith with forge_at_villagers villagers or more.
    std::int32_t retreat_morale = 0;
    std::int32_t formation_engage_tiles = 0;
    std::int32_t forge_at_villagers = 0;
    // Market (C3): it builds one with market_at_villagers villagers (0 = never). It sells a lot
    // of whatever is above market_sell_above (0 = never sells) and, with the gold above
    // market_keep_gold, buys what it has least of according to its split, if the lot costs no
    // more than market_max_price. What is saved turns into nothing; traded, it does.
    std::int32_t market_at_villagers = 0;
    std::int32_t market_keep_gold = 0;
    std::int32_t market_sell_above = 0;
    std::int32_t market_max_price = 0;
    bool defend_forced_march = false;  // back at forced march if the base is attacked
    // Levels (D4): it decides only one in every think_every times it is its turn (reaction
    // time; 1 = always). Thinking more slowly is not cheating in reverse.
    std::int32_t think_every = 1;
    // supply: a unit that is not fighting goes back to resupply when its rations or its
    // ammunition fall below this % of what it can carry.
    std::int32_t resupply_percent = 0;
    // Reserve for rations: it does not spend on anything else this % of the cost of a ration
    // for each own unit that eats (if it spends it all, nobody will be able to eat).
    std::int32_t upkeep_reserve_percent = 0;
    // logistics: if the target is more than camp_distance_tiles from every own supply
    // source, a camp camp_offset_tiles from it (on the way from the
    // base), supplied by convoy_carriers baggage units.
    // camp_distance_tiles = 0: no camps. The baggage (convoy_carriers units)
    // follows the army on campaign baggage_offset_tiles behind, towards the base.
    std::int32_t camp_distance_tiles = 0;
    std::int32_t camp_offset_tiles = 0;
    std::int32_t convoy_carriers = 0;
    std::int32_t baggage_offset_tiles = 0;
    // Siege: with the camp in use, it assembles up to this many siege engines there.
    std::int32_t siege_engines = 0;
    // The camp is only built with its army on campaign at this distance from the
    // target or less (it holds the ground).
    std::int32_t siege_front_tiles = 0;
    // explore: while it knows no vital enemy building, scouts idle units
    // (those of raid_unit first) cover the unexplored, through the points of a
    // grid of explore_step_tiles tiles, the nearest first.
    std::int32_t scouts = 0;
    std::int32_t explore_step_tiles = 1;
    std::vector<UnitTypeId> army;            // training cycle in the barracks
};

// data/config/engine.toml, section [ai]. Types already resolved to ids.
struct AiParams {
    std::int32_t think_interval_ticks = 1;  // how often it decides (spread among players)
    // With fog, the enemy army seen is remembered and the memory fades by this
    // fraction (per thousand) at every decision: what is no longer seen is gradually forgotten.
    std::int32_t enemy_memory_decay_permille = 0;
    // Types any profile uses (they will depend on the civilisation, not on the difficulty).
    UnitTypeId worker_type = 0;
    BuildingTypeId house = 0;
    BuildingTypeId barracks = 0;
    BuildingTypeId farm = 0;
    std::optional<BuildingTypeId> workshop;  // siege workshop (workshop module)
    std::optional<BuildingTypeId> camp;      // field camp (logistics module)
    std::optional<UnitTypeId> carrier;       // convoy baggage (logistics module)
    std::optional<UnitTypeId> siege_engine;  // assembled at the camp (trebuchet)
    std::array<BuildingTypeId, kResourceCount> dropoff{};  // store for each resource
    Stock ladder_cost{};  // siege ladder (from [climb]; assault module)
    std::optional<BuildingTypeId> medical_post;  // medical module
    std::optional<UnitTypeId> surgeon;           // medical module
    std::optional<BuildingTypeId> tower;         // towers module
    std::optional<BuildingTypeId> forge;         // blacksmith module
    std::optional<BuildingTypeId> market;        // market module
    ArmorClassId cavalry_class = 0;              // tactics module (from [formation])
    std::vector<AiProfile> profiles;
};

// Player controlled by the AI and its profile (index in AiParams::profiles).
struct AiSeat {
    PlayerId player = 0;
    std::uint8_t profile = 0;
};

// Own state of each AI-controlled player (part of the hash).
struct AiPlayerState {
    PlayerId player = 0;
    std::int32_t wave_size = 0;
    std::int32_t army_cycle = 0;
    std::int32_t waves_sent = 0;
    std::vector<entt::entity> scouts;       // exploradores en curso
    std::vector<TileCoord> scout_targets;   // point each one is heading for (parallel to scouts)
    std::vector<TileCoord> explore_done;    // puntos visitados o inalcanzables: no se repiten
    std::vector<std::int64_t> enemy_seen_milli;  // by type: remembered enemy units (thousandths)
    std::vector<entt::entity> ambushers;    // ambushing ranged units (ambush module)
    TileCoord ambush_spot{-1, -1};          // their forest clearing (-1: not chosen)
};

class AiSystem {
public:
    // supply: the same supply rules the simulation applies.
    AiSystem(const AiParams& params, const SupplyParams& supply, const std::vector<AiSeat>& seats);

    // Decides for the players whose turn it is this tick and adds their orders to out
    // (they are applied in this same tick, after those of the human player).
    // vision: fog of war (the AI only knows what it sees and remembers); null = sees everything.
    // market: market prices (the same for everyone); null = no trade.
    void think(const entt::registry& registry, const EconomySystem& economy, const PassGrid& grid, Tick tick,
               std::vector<Command>& out, const VisionSystem* vision = nullptr, const MarketSystem* market = nullptr);

    [[nodiscard]] const std::vector<AiPlayerState>& players() const noexcept { return players_; }
    // One more player passes to the AI (taking over from someone who leaves). Ignored if it already is,
    // if it does not exist (player_count) or if the profile does not exist.
    void add_seat(AiSeat seat, std::size_t player_count);
    void hash_into(StateHasher& h) const;

private:
    AiParams params_;
    SupplyParams supply_;
    std::vector<AiPlayerState> players_;
    std::vector<std::uint8_t> profiles_;  // profile of each player in players_
};

}  // namespace realms::sim
