#pragma once

// Simulation world: map, units, economy and orders. All the state that influences
// the future is part of state_hash(); the presentation only sees snapshots.

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include <entt/entity/registry.hpp>

#include "sim/ai.hpp"
#include "sim/combat.hpp"
#include "sim/disease.hpp"
#include "sim/economy.hpp"
#include "sim/fire.hpp"
#include "sim/fixed.hpp"
#include "sim/map_gen.hpp"
#include "sim/climb.hpp"
#include "sim/fatigue.hpp"
#include "sim/formation.hpp"
#include "sim/garrison.hpp"
#include "sim/market.hpp"
#include "sim/medicine.hpp"
#include "sim/morale.hpp"
#include "sim/movement.hpp"
#include "sim/objectives.hpp"
#include "sim/rng.hpp"
#include "sim/season.hpp"
#include "sim/supply.hpp"
#include "sim/tick.hpp"
#include "sim/tile_map.hpp"
#include "sim/units.hpp"
#include "sim/vision.hpp"

namespace realms::sim {

// Loose test units (movement, bench): count units of one type of the given
// player, spread over a square of area_tiles tiles centred on the map.
struct DemoParams {
    std::uint64_t seed = 0;
    UnitTypeId unit_type = 0;
    PlayerId player = 0;
    std::int32_t count = 0;
    std::int32_t area_tiles = 0;
};

// Resource nodes around each start: the first one at random at a Chebyshev
// distance in [min_distance, max_distance] from the centre of the starting building; the
// next ones, at the free site nearest to the first (they form a group).
struct StartNodes {
    NodeTypeId type = 0;
    std::int32_t count = 0;
    std::int32_t min_distance = 0;
    std::int32_t max_distance = 0;
};

// Match setup (data/config/engine.toml, section [setup]). Without starts
// there are no players with an economy: it is the world of the movement tests and of the bench.
struct SetupParams {
    std::uint64_t seed = 0;
    std::vector<TileCoord> starts;  // one per player: desired centre of the starting building
    std::int32_t start_search_radius = 0;
    std::int32_t min_start_region_tiles = 0;  // the start's region must be at least this large
    BuildingTypeId start_building = 0;
    UnitTypeId start_unit = 0;
    std::int32_t start_units = 0;
    Stock start_stock{};
    std::vector<StartNodes> near_start;
    // Forests: a tree on each forest_terrain tile with probability density / 1000,
    // except within clear_radius tiles of a start.
    TerrainId forest_terrain = 0;
    NodeTypeId tree_type = 0;
    std::int32_t tree_density_permille = 0;
    std::int32_t clear_radius = 0;
};

// Hand-made scenario (F3): its own map and objects instead of the generator and of the
// match setup. With width = 0, a generated match as usual.
struct ScenarioPlacement {
    enum class Kind : std::uint8_t { Unit, Building, Node };
    Kind kind = Kind::Unit;
    std::uint8_t type = 0;  // UnitTypeId, BuildingTypeId o NodeTypeId
    PlayerId owner = 0;     // unidades y edificios
    TileCoord at;           // tile of the unit, or origin of the building or resource
    Stock store{};          // camps (F4): their supply store at the start
};

struct ScenarioParams {
    std::int32_t width = 0;
    std::int32_t height = 0;
    std::vector<TerrainId> terrain;       // width * height, fila a fila
    std::vector<std::uint8_t> elevation;  // width * height
    std::vector<ScenarioPlacement> placements;
    std::int32_t players = 0;
    std::vector<Stock> stocks;           // starting store per player (empty: that of [setup])
    std::vector<Objective> objectives;   // F4: objectives of the match (empty: conquest)

    [[nodiscard]] bool active() const noexcept { return width > 0 && height > 0; }
};

struct WorldParams {
    MapGenParams map;
    ScenarioParams scenario;
    std::vector<std::uint8_t> passable_by_terrain;  // by TerrainId
    std::vector<std::uint8_t> buildable_by_terrain; // by TerrainId (empty: everything passable)
    std::vector<UnitType> unit_types;                // by UnitTypeId
    std::vector<BuildingType> building_types;        // by BuildingTypeId
    std::vector<ResourceNodeType> node_types;        // by NodeTypeId
    std::vector<UpgradeType> upgrades;               // by UpgradeId (blacksmith, C1)
    MovementParams movement;
    EconomyParams economy;
    CombatParams combat;
    FireParams fire;
    SupplyParams supply;
    MedicineParams medicine;
    DiseaseParams disease;  // H3: disease in camp
    MoraleParams morale;
    FatigueParams fatigue;
    GarrisonParams garrison;
    ClimbParams climb;
    FormationParams formation;
    MarketParams market;
    VisionParams vision;
    ObjectiveParams objectives;
    SeasonParams season;  // H2: campaign season
    AiParams ai;
    std::vector<AiSeat> ai_players;  // players controlled by the AI and their profile
    SetupParams setup;
    DemoParams demo;
};

struct SnapshotEntity {
    std::uint32_t id = 0;
    Position pos;
    UnitTypeId type = 0;
    PlayerId owner = 0;
    WorkerTask task = WorkerTask::Idle;
    std::uint32_t work_building = kNoObject;  // villager: building of its task (construction, store, post)
    Resource carry_kind = Resource::Food;
    std::int32_t carried = 0;
    std::int32_t hp = 0;
    std::int32_t max_hp = 0;
    std::int32_t level = 0;
    std::int32_t xp = 0;
    std::int32_t hero_name = -1;  // index in the list of hero names; -1 = not a hero
    Stance stance = Stance::Aggressive;
    std::int32_t rations = 0;      // rations it carries (maximum: SupplyStats of the type)
    std::int32_t ammo = 0;         // ammunition it carries
    bool hungry = false;           // needs rations and has none left
    bool sick = false;             // sick (H3, disease in camp)
    Stock load{};                  // baggage: what it carries
    ConvoyTask convoy = ConvoyTask::Idle;
    std::uint32_t care_post = kNoObject;  // medical post it is going to or is in
    bool admitted = false;                // admitted to it
    bool reorganizing = false;            // after discharge, still unable to attack
    bool tending = false;                 // tends the medical post work_building
    std::int32_t morale = -1;             // moral (0..kFullMorale); -1 = no tiene
    bool routing = false;                 // en desbandada
    std::int32_t fatigue = -1;            // cansancio (0..kFullFatigue); -1 = no se cansa
    bool forced_march = false;            // a paso forzado
    bool garrisoned = false;              // inside a tower (not drawn)
    bool climbing = false;                // going up a ladder
    FormationKind formation = FormationKind::None;
    bool formation_active = false;        // there are enough in formation around
    bool caravan = false;                 // on a caravan route between markets
    // Combat in progress, for the presentation (F1): where it faces and at what point of the blow it is.
    bool has_target = false;
    Position target_pos;
    std::int32_t cooldown = 0;            // ticks until the next blow
    std::uint8_t seen_by = 0xFF;          // bit p: player p sees it (fog of war)
};

// What happened in the last tick, for the sound (F2): blows and shots.
struct SnapshotHit {
    Position pos;
    UnitTypeId attacker_type = 0;
    bool building = false;  // the target was a building
};
struct SnapshotShot {
    Position pos;
    UnitTypeId type = 0;  // quien dispara
};

enum class ObjectKind : std::uint8_t { Building, Resource };

// Static object (building or resource node).
struct SnapshotObject {
    std::uint32_t id = 0;
    ObjectKind kind = ObjectKind::Resource;
    std::uint8_t type = 0;  // BuildingTypeId o NodeTypeId
    PlayerId owner = 0;     // solo edificios
    TileCoord origin;
    std::int32_t size = 1;
    std::int32_t amount = 0;         // nodos: cantidad restante
    std::int32_t hp = 0;             // edificios
    std::int32_t progress = 0;       // edificios: ticks de obra acumulados
    bool complete = true;
    std::vector<UnitTypeId> queue;   // buildings that produce
    std::int32_t queue_progress = 0; // ticks of the first in the queue
    std::int32_t fire = 0;           // buildings: fire intensity (0 = no fire)
    bool burned = false;             // edificios de piedra quemados (inutilizados)
    Stock store{};                   // camps: their supply store
    std::uint8_t seen_by = 0xFF;     // bit p: player p sees it now (fog of war)
    TileCoord rally{-1, -1};         // buildings that produce: rally point (-1: none)
    std::int32_t garrison = 0;       // torres: unidades dentro
    std::int32_t research = -1;      // blacksmith: upgrade in progress (-1: none)
    std::int32_t research_progress = 0;
};

// Read-only copy of the state being presented. The renderer never touches the registry.
// The terrain map is shared without copying (O(1) per tick): the simulation never
// modifies it; occupancy by buildings and resources lives in PassGrid and reaches the
// presentation as objects.
struct Snapshot {
    Tick tick = 0;
    std::shared_ptr<const TileMap> map;
    std::vector<SnapshotEntity> entities;
    std::vector<SnapshotObject> objects;
    std::vector<PlayerState> players;
    std::vector<Position> projectiles;
    std::vector<SnapshotHit> hits;    // blows of the last tick
    std::vector<SnapshotShot> shots;  // shots of the last tick
    // Fog of war: daylight (% of sight), layer per player (Fog per tile;
    // empty if there is no fog) and enemy buildings remembered by each player.
    std::int32_t daylight_percent = 100;
    std::uint8_t season = kSummer;  // H2: index of the season (season_at)
    std::vector<std::shared_ptr<const std::vector<std::uint8_t>>> fog;
    std::vector<std::vector<RememberedBuilding>> memory;
    std::array<std::int32_t, kResourceCount> market_prices{};  // oro por lote (C3)
    // Scenario objectives (F4), in the order of ObjectiveSystem::objectives().
    std::vector<ObjectiveStatus> objectives;
    std::int32_t winner = -1;  // player who has fulfilled them all; -1 = nobody yet
};

class World {
public:
    explicit World(const WorldParams& params);

    // Queues an order. It is applied at the start of tick command.tick (or of the next
    // step() if that tick has already passed), in the order in which it was queued.
    void issue(Command command);

    void step();

    [[nodiscard]] Tick tick() const noexcept { return tick_; }
    [[nodiscard]] const TileMap& map() const noexcept { return *map_; }
    [[nodiscard]] const MovementSystem& movement() const noexcept { return movement_; }
    [[nodiscard]] const EconomySystem& economy() const noexcept { return economy_; }
    [[nodiscard]] const CombatSystem& combat() const noexcept { return combat_; }
    [[nodiscard]] const FireSystem& fire() const noexcept { return fire_; }
    [[nodiscard]] const SupplySystem& supply() const noexcept { return supply_; }
    [[nodiscard]] const MedicineSystem& medicine() const noexcept { return medicine_; }
    [[nodiscard]] const DiseaseSystem& disease() const noexcept { return disease_; }
    [[nodiscard]] const MoraleSystem& morale() const noexcept { return morale_; }
    [[nodiscard]] const FatigueSystem& fatigue() const noexcept { return fatigue_; }
    [[nodiscard]] const GarrisonSystem& garrison() const noexcept { return garrison_; }
    [[nodiscard]] const ClimbSystem& climb() const noexcept { return climb_; }
    [[nodiscard]] const FormationSystem& formation() const noexcept { return formation_; }
    [[nodiscard]] const MarketSystem& market() const noexcept { return market_; }
    [[nodiscard]] const VisionSystem& vision() const noexcept { return vision_; }
    [[nodiscard]] const AiSystem& ai() const noexcept { return ai_; }
    [[nodiscard]] const ObjectiveSystem& objectives() const noexcept { return objectives_; }
    [[nodiscard]] std::uint8_t season() const noexcept { return season_at(season_, tick_); }
    [[nodiscard]] const entt::registry& registry() const noexcept { return registry_; }
    // Only to set up scenarios in tests and tools: touching the state outside
    // orders breaks replays.
    [[nodiscard]] entt::registry& registry_for_setup() noexcept { return registry_; }
    [[nodiscard]] std::uint64_t state_hash() const;
    void write_snapshot(Snapshot& out) const;

    // Read-only queries for the interface (placement ghost, right click).
    [[nodiscard]] bool can_place(BuildingTypeId type, TileCoord origin) const;
    // Something size x size fits with that origin (free and passable): scenario editor.
    [[nodiscard]] bool can_place_size(std::int32_t size, TileCoord origin) const;
    [[nodiscard]] bool meets_requirements(PlayerId player, BuildingTypeId type) const {
        return economy_.meets_requirements(registry_, player, type);
    }
    [[nodiscard]] std::optional<std::uint32_t> object_at(TileCoord c) const;
    [[nodiscard]] const PlayerState& player_state(PlayerId p) const { return economy_.players()[p]; }

    // Scenario setup and tests. They are not orders: they are not recorded and do not travel over the
    // network. Occupancy changes are applied at the start of the next step().
    std::uint32_t spawn_unit(PlayerId player, UnitTypeId type, TileCoord tile);
    std::optional<std::uint32_t> spawn_building(PlayerId player, BuildingTypeId type, TileCoord origin,
                                                bool complete);
    std::optional<std::uint32_t> spawn_node(NodeTypeId type, TileCoord origin);
    void set_stock(PlayerId player, const Stock& stock);
    // Health of a unit or building (test scenarios: wounded, ruins).
    void set_hp(std::uint32_t entity, std::int32_t hp);

private:
    void setup_game(const SetupParams& setup);
    void spawn_demo_units(const DemoParams& demo);
    void apply_command(const Command& command);
    // Waypoints: whoever has reached their destination (or is stopped) goes to the next one; a
    // villager whose point is a resource they can work starts gathering it.
    void advance_waypoints();

    std::shared_ptr<TileMap> map_;
    MovementSystem movement_;
    EconomySystem economy_;
    CombatSystem combat_;
    FireSystem fire_;
    SupplySystem supply_;
    MedicineSystem medicine_;
    DiseaseSystem disease_;
    MoraleSystem morale_;
    FatigueSystem fatigue_;
    GarrisonSystem garrison_;
    ClimbSystem climb_;
    FormationSystem formation_;
    MarketSystem market_;
    VisionSystem vision_;
    AiSystem ai_;
    ObjectiveSystem objectives_;
    SeasonParams season_;
    entt::registry registry_;
    Xoshiro256pp rng_;
    struct StartSite {
        std::optional<entt::entity> building;
        TileCoord center;
        std::uint32_t region = 0;  // terrain component where it is
    };
    [[nodiscard]] std::vector<Footprint> starts_footprints(const std::vector<StartSite>& starts) const;
    void open_paths(const std::vector<Footprint>& feet, NodeTypeId tree_type);
    void place_scenario(const ScenarioParams& scenario, const Stock& stock);

    std::vector<Command> pending_;
    std::vector<Command> ai_orders_;
    std::uint32_t next_order_id_ = 1;
    Tick tick_ = 0;
};

}  // namespace realms::sim
