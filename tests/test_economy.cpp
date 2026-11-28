// Economy tests (M3): exact gathering times, conservation of resources,
// exhaustion, queues with cost and refund, pause for population, construction, and the
// incremental pathfinding update when objects block or free tiles.

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <vector>

#include <doctest/doctest.h>

#include "sim/map_gen.hpp"
#include "sim/path/grid.hpp"
#include "sim/path/hpa.hpp"
#include "sim/rng.hpp"
#include "sim/world.hpp"
#include "test_helpers.hpp"

using realms::sim::Building;
using realms::sim::Command;
using realms::sim::CommandType;
using realms::sim::GridSearch;
using realms::sim::HpaGraph;
using realms::sim::MoveGoal;
using realms::sim::PassGrid;
using realms::sim::Position;
using realms::sim::ProductionQueue;
using realms::sim::Resource;
using realms::sim::ResourceNode;
using realms::sim::TileCoord;
using realms::sim::TileMap;
using realms::sim::Unit;
using realms::sim::Worker;
using realms::sim::WorkerTask;
using realms::sim::World;
using realms::sim::WorldParams;
using realms::sim::Xoshiro256pp;
using realms::test::kBerries;
using realms::test::kCenter;
using realms::test::kHouse;
using realms::test::kSoldier;
using realms::test::kTree;
using realms::test::kVillager;
using realms::test::stock;

namespace {

constexpr auto kWood = realms::sim::resource_index(Resource::Wood);
constexpr auto kFood = realms::sim::resource_index(Resource::Food);

// Open field (all passable), no demonstration units: the geometry of
// each test is set by the test itself.
WorldParams open_field() {
    WorldParams p = realms::test::test_world_params(0, 16);
    p.map.bands = {{realms::sim::kElevationRange, 1}};
    return p;
}

entt::entity ent(std::uint32_t id) {
    return static_cast<entt::entity>(id);
}

Command command(CommandType type, std::vector<std::uint32_t> units = {},
                std::uint32_t object = realms::sim::kNoObject) {
    Command c;
    c.type = type;
    c.units = std::move(units);
    c.object = object;
    return c;
}

void run(World& world, std::int32_t ticks) {
    for (std::int32_t i = 0; i < ticks; ++i) {
        world.step();
    }
}

std::int32_t units_of(const World& world, realms::sim::UnitTypeId type) {
    std::int32_t n = 0;
    const auto units = world.registry().view<const Unit>();
    for (const entt::entity e : units) {
        n += units.get<const Unit>(e).type == type ? 1 : 0;
    }
    return n;
}

bool all_on_passable_tiles(const World& world) {
    const auto positions = world.registry().view<const Position>();
    for (const entt::entity e : positions) {
        const Position& p = positions.get<const Position>(e);
        if (!world.movement().grid().passable({p.x.floor_to_int(), p.y.floor_to_int()})) {
            return false;
        }
    }
    return true;
}

}  // namespace

TEST_CASE("HPA*: the incremental rebuild is identical to building from scratch") {
    const TileMap map = realms::sim::generate_map(realms::test::test_map_params());
    const std::vector<std::uint8_t> passable{0, 1, 1};
    PassGrid grid(map, passable);
    GridSearch search(map.width(), map.height());
    const realms::sim::HpaParams params{16, 8};
    HpaGraph incremental(grid, params, search);
    Xoshiro256pp rng(99);
    std::int32_t recomputed_total = 0;
    for (std::int32_t round = 0; round < 12; ++round) {
        // Blocks (or, every three rounds, frees) some random rectangles, as a
        // batch of buildings or of felled trees would.
        std::vector<std::uint8_t> dirty(incremental.sector_count(), 0);
        for (std::int32_t k = 0; k < 4; ++k) {
            const auto x0 = static_cast<std::int32_t>(rng.next_below(250));
            const auto y0 = static_cast<std::int32_t>(rng.next_below(250));
            const auto size = 1 + static_cast<std::int32_t>(rng.next_below(4));
            for (std::int32_t y = y0; y < y0 + size; ++y) {
                for (std::int32_t x = x0; x < x0 + size; ++x) {
                    grid.set_blocked({x, y}, round % 3 != 2);
                    dirty[static_cast<std::size_t>(incremental.sector_of({x, y}))] = 1;
                }
            }
        }
        grid.relabel_components();
        recomputed_total += incremental.rebuild(grid, dirty, search);
        const HpaGraph fresh(grid, params, search);
        REQUIRE(incremental.same_graph(fresh));
    }
    MESSAGE("sectors recomputed in 12 rounds of 4 changes: " << recomputed_total << " of "
                                                                 << 12 * static_cast<std::int32_t>(incremental.sector_count()));
    // Each change touches 1-4 sectors and at most their neighbours change portals.
    CHECK(recomputed_total < 12 * 4 * 9);
}

TEST_CASE("Grid: blocking and freeing tiles changes passability and components") {
    TileMap map(8, 1);
    const std::vector<std::uint8_t> passable{1};
    PassGrid grid(map, passable);
    CHECK(grid.component({0, 0}) == grid.component({7, 0}));
    grid.set_blocked({4, 0}, true);
    CHECK_FALSE(grid.passable({4, 0}));
    CHECK(grid.terrain_passable({4, 0}));
    grid.relabel_components();
    CHECK(grid.component({0, 0}) != grid.component({7, 0}));
    CHECK(grid.component_size(grid.component({0, 0})) == 4);
    grid.set_blocked({4, 0}, false);
    grid.relabel_components();
    CHECK(grid.component({0, 0}) == grid.component({7, 0}));
}

TEST_CASE("Economy: a villager next to the tree and the store gathers with the exact timing") {
    World world(open_field());
    world.spawn_building(0, kCenter, {100, 100}, true);  // occupies 100..102
    const auto tree = world.spawn_node(kTree, {104, 101});
    REQUIRE(tree);
    // On tile (103, 101): 0.5 tiles from the town centre and from the tree.
    const std::uint32_t v = world.spawn_unit(0, kVillager, {103, 101});
    const std::int32_t start_wood = world.player_state(0).stock[kWood];
    world.issue(command(CommandType::Gather, {v}, *tree));

    // Wood: 12 ticks per unit, 10 per trip. One unit every 12 ticks from the
    // first; with 10 carried, it unloads on the next tick. Cycle: 12 * 10 + 1 = 121.
    constexpr std::int32_t kCycle = 12 * 10 + 1;
    run(world, kCycle - 1);
    CHECK(world.player_state(0).stock[kWood] == start_wood);
    CHECK(world.registry().get<Worker>(ent(v)).carried == 10);
    CHECK(world.registry().get<Worker>(ent(v)).task == WorkerTask::Deliver);
    run(world, 1);
    CHECK(world.player_state(0).stock[kWood] == start_wood + 10);
    run(world, kCycle);
    CHECK(world.player_state(0).stock[kWood] == start_wood + 20);
    CHECK(world.registry().get<ResourceNode>(ent(*tree)).amount == 80);
    // It did not move: no internal movement order.
    CHECK_FALSE(world.registry().all_of<MoveGoal>(ent(v)));
}

TEST_CASE("Economy: resources are conserved (gathered = delivered + in hand)") {
    World world(open_field());
    world.spawn_building(0, kCenter, {100, 100}, true);
    std::vector<std::uint32_t> trees;
    for (std::int32_t i = 0; i < 4; ++i) {
        trees.push_back(*world.spawn_node(kTree, {110 + 2 * i, 108}));
    }
    std::vector<std::uint32_t> villagers;
    for (std::int32_t i = 0; i < 6; ++i) {
        villagers.push_back(world.spawn_unit(0, kVillager, {98 + i, 98}));
    }
    const std::int32_t start_wood = world.player_state(0).stock[kWood];
    world.issue(command(CommandType::Gather, villagers, trees[0]));
    const std::int32_t total = 4 * 100;
    for (std::int32_t t = 0; t < 3000; ++t) {
        world.step();
        std::int32_t remaining = 0;
        const auto nodes = world.registry().view<const ResourceNode>();
        for (const entt::entity e : nodes) {
            remaining += nodes.get<const ResourceNode>(e).amount;
        }
        std::int32_t carried = 0;
        const auto workers = world.registry().view<const Worker>();
        for (const entt::entity e : workers) {
            carried += workers.get<const Worker>(e).carried;
        }
        REQUIRE(world.player_state(0).stock[kWood] - start_wood + carried + remaining == total);
    }
    // In 150 s, 6 villagers at 12 ticks per unit and with short walks exhaust the trees.
    MESSAGE("wood delivered: " << world.player_state(0).stock[kWood] - start_wood);
    CHECK(world.player_state(0).stock[kWood] - start_wood > 200);
    CHECK(all_on_passable_tiles(world));
}

TEST_CASE("Economy: an exhausted node frees its tile and the villager looks for another nearby") {
    World world(open_field());
    world.spawn_building(0, kCenter, {100, 100}, true);
    const auto bush = world.spawn_node(kBerries, {104, 101});  // 20 food
    const auto other = world.spawn_node(kBerries, {106, 104});
    const std::uint32_t v = world.spawn_unit(0, kVillager, {103, 101});
    world.issue(command(CommandType::Gather, {v}, *bush));
    world.step();
    REQUIRE_FALSE(world.movement().grid().passable({104, 101}));
    // Food: 10 ticks per unit; 20 units, two trips.
    run(world, 2 * (10 * 10 + 1) + 5);
    CHECK_FALSE(world.registry().valid(ent(*bush)));
    CHECK(world.movement().grid().passable({104, 101}));
    CHECK(world.object_at({104, 101}) == std::nullopt);
    const Worker& w = world.registry().get<Worker>(ent(v));
    CHECK(w.task == WorkerTask::Gather);
    CHECK(w.node == ent(*other));
    run(world, 600);
    // No starting store: 20 from the first bush and 20 from the second, already exhausted.
    CHECK(world.player_state(0).stock[kFood] == 40);
}

TEST_CASE("Economy: the queue charges when queuing, refunds when cancelling and respects the capacity") {
    World world(open_field());
    const auto center = *world.spawn_building(0, kCenter, {100, 100}, true);
    world.set_stock(0, stock(1000, 0, 0, 0));
    Command train = command(CommandType::Train, {}, center);
    train.kind = kVillager;
    for (std::int32_t i = 0; i < 7; ++i) {
        world.issue(train);
    }
    world.step();
    const auto& q = world.registry().get<ProductionQueue>(ent(center));
    CHECK(q.items.size() == 5);  // capacity 5: two rejected without charging
    CHECK(world.player_state(0).stock[kFood] == 1000 - 5 * 50);

    world.issue(command(CommandType::CancelTrain, {}, center));
    world.issue(command(CommandType::CancelTrain, {}, center));
    world.step();
    CHECK(q.items.size() == 3);
    CHECK(world.player_state(0).stock[kFood] == 1000 - 3 * 50);

    // Without resources nothing is queued.
    world.set_stock(0, stock(10, 0, 0, 0));
    world.issue(train);
    world.step();
    CHECK(q.items.size() == 3);
    CHECK(world.player_state(0).stock[kFood] == 10);

    // Another player cannot use the building.
    Command foreign = train;
    foreign.player = 1;
    world.issue(foreign);
    world.step();
    CHECK(q.items.size() == 3);
}

TEST_CASE("Economy: without population room the queue stops and continues once a house is built") {
    World world(open_field());
    const auto center = *world.spawn_building(0, kCenter, {100, 100}, true);  // 5 places
    for (std::int32_t i = 0; i < 5; ++i) {
        world.spawn_unit(0, kVillager, {90 + i, 90});
    }
    world.set_stock(0, stock(500, 0, 0, 0));
    Command train = command(CommandType::Train, {}, center);
    train.kind = kVillager;
    world.issue(train);
    run(world, 200 + 50);  // more than the training time
    const auto& q = world.registry().get<ProductionQueue>(ent(center));
    CHECK(units_of(world, kVillager) == 5);
    CHECK(q.items.size() == 1);
    CHECK(q.progress == 0);
    CHECK(world.player_state(0).population == 5);
    CHECK(world.player_state(0).population_cap == 5);

    world.spawn_building(0, kHouse, {110, 90}, true);
    run(world, 200 + 1);
    CHECK(units_of(world, kVillager) == 6);
    CHECK(q.items.empty());
    CHECK(world.player_state(0).population == 6);
    CHECK(world.player_state(0).population_cap == 10);
}

TEST_CASE("Economy: the produced unit appears next to the building, on a free tile") {
    World world(open_field());
    const auto center = *world.spawn_building(0, kCenter, {100, 100}, true);
    world.set_stock(0, stock(1000, 0, 0, 1000));
    Command train = command(CommandType::Train, {}, center);
    train.kind = kSoldier;
    world.issue(train);
    world.issue(train);
    run(world, 2 * 100 + 1);
    CHECK(units_of(world, kSoldier) == 2);
    const auto units = world.registry().view<const Position, const Unit>();
    for (const entt::entity e : units) {
        const Position& p = units.get<const Position>(e);
        const TileCoord t{p.x.floor_to_int(), p.y.floor_to_int()};
        CHECK(world.movement().grid().passable(t));
        CHECK(std::max(std::abs(t.x - 101), std::abs(t.y - 101)) <= 3);
    }
}

TEST_CASE("Economy: three builders finish in a third of the time of one") {
    auto build_ticks = [](std::int32_t builders) {
        World world(open_field());
        world.set_stock(0, stock(0, 100, 0, 0));
        std::vector<std::uint32_t> ids;
        // Next to the house's footprint (110..111, 100..101), without stepping on it.
        const TileCoord spots[] = {{109, 100}, {112, 101}, {110, 102}};
        for (std::int32_t i = 0; i < builders; ++i) {
            ids.push_back(world.spawn_unit(0, kVillager, spots[i]));
        }
        Command place = command(CommandType::Place, ids);
        place.kind = kHouse;
        place.target = {110, 100};
        world.issue(place);
        world.step();
        const auto house = world.object_at({110, 100});
        REQUIRE(house);
        CHECK(world.player_state(0).stock[kWood] == 70);  // charged when placed
        std::int32_t ticks = 1;
        while (!world.registry().get<Building>(ent(*house)).complete && ticks < 2000) {
            world.step();
            ++ticks;
        }
        CHECK(world.registry().get<realms::sim::Health>(ent(*house)).hp == 500);
        world.step();  // population is recounted at the start of each tick
        CHECK(world.player_state(0).population_cap == 5);
        return ticks;
    };
    const std::int32_t one = build_ticks(1);
    const std::int32_t three = build_ticks(3);
    MESSAGE("house of 300 work ticks: 1 builder " << one << " ticks, 3 builders " << three);
    CHECK(one == 300);
    CHECK(three == 100);
}

TEST_CASE("Economy: an invalid placement neither charges nor blocks") {
    World world(open_field());
    world.set_stock(0, stock(0, 100, 0, 0));
    const std::uint32_t v = world.spawn_unit(0, kVillager, {120, 120});
    world.spawn_node(kTree, {131, 130});
    Command place = command(CommandType::Place, {v});
    place.kind = kHouse;
    SUBCASE("on top of a unit") {
        place.target = {119, 119};
    }
    SUBCASE("on top of a tree") {
        place.target = {130, 130};
    }
    SUBCASE("off the map") {
        place.target = {255, 10};
    }
    world.issue(place);
    world.step();
    CHECK(world.player_state(0).stock[kWood] == 100);
    CHECK(world.registry().view<const Building>().size() == 0);
}

TEST_CASE("Economy: a building that cuts the path forces a replan without stepping on it") {
    WorldParams p = open_field();
    World world(p);
    std::vector<std::uint32_t> single{world.spawn_unit(0, kSoldier, {60, 100})};
    std::vector<std::uint32_t> group;
    for (std::int32_t i = 0; i < 12; ++i) {
        group.push_back(world.spawn_unit(0, kSoldier, {60 + i % 4, 110 + i / 4}));
    }
    world.issue(realms::test::move_order(0, single, {100, 100}));
    world.issue(realms::test::move_order(0, group, {100, 111}));
    run(world, 40);
    // 3x3 walls placed across both routes when they are already on the way.
    for (std::int32_t y = 95; y <= 116; y += 3) {
        REQUIRE(world.spawn_building(0, kCenter, {80, y}, true));
    }
    std::int32_t invalidated = 0;
    for (std::int32_t t = 0; t < 2000; ++t) {
        world.step();
        invalidated += world.movement().last_stats().paths_invalidated;
        REQUIRE(all_on_passable_tiles(world));
    }
    CHECK(invalidated >= 1);
    std::int32_t arrived = 0;
    const auto goals = world.registry().view<const MoveGoal>();
    for (const entt::entity e : goals) {
        arrived += goals.get<const MoveGoal>(e).arrived ? 1 : 0;
    }
    MESSAGE("paths invalidated: " << invalidated << "; arrivals: " << arrived << " of 13");
    CHECK(arrived == 13);
    // The graph after the changes is the same as one built from scratch.
    GridSearch search(256, 256);
    CHECK(world.movement().hpa().same_graph(HpaGraph(world.movement().grid(), p.movement.hpa, search)));
}

TEST_CASE("Economy: Move cancels the task and Build on a store unloads") {
    World world(open_field());
    const auto center = *world.spawn_building(0, kCenter, {100, 100}, true);
    const auto tree = *world.spawn_node(kTree, {104, 101});
    const std::uint32_t v = world.spawn_unit(0, kVillager, {103, 101});
    world.issue(command(CommandType::Gather, {v}, tree));
    run(world, 12 * 5);
    CHECK(world.registry().get<Worker>(ent(v)).carried == 5);
    world.issue(realms::test::move_order(world.tick(), {v}, {110, 110}));
    world.step();
    CHECK(world.registry().get<Worker>(ent(v)).task == WorkerTask::Idle);
    CHECK(world.registry().get<Worker>(ent(v)).carried == 5);  // the load is kept
    run(world, 400);
    const std::int32_t before = world.player_state(0).stock[kWood];
    world.issue(command(CommandType::Build, {v}, center));
    for (std::int32_t t = 0; t < 600 && world.registry().get<Worker>(ent(v)).carried > 0; ++t) {
        world.step();
    }
    CHECK(world.player_state(0).stock[kWood] == before + 5);
    // After unloading it goes back to its tree.
    CHECK(world.registry().get<Worker>(ent(v)).task == WorkerTask::Gather);
    CHECK(world.registry().get<Worker>(ent(v)).node == ent(tree));
}

TEST_CASE("Setup: starting building, villagers and resources near each player") {
    WorldParams p = realms::test::test_world_params(0, 16);
    p.setup.seed = 11;
    p.setup.starts = {{60, 60}, {196, 196}};
    p.setup.start_search_radius = 60;
    p.setup.min_start_region_tiles = 2000;
    p.setup.start_building = kCenter;
    p.setup.start_unit = kVillager;
    p.setup.start_units = 4;
    p.setup.start_stock = stock(200, 200, 100, 100);
    p.setup.near_start = {{realms::test::kGoldMine, 1, 6, 10}, {kBerries, 5, 4, 7}};
    p.setup.forest_terrain = 2;
    p.setup.tree_type = kTree;
    p.setup.tree_density_permille = 300;
    p.setup.clear_radius = 7;
    const World world(p);
    realms::sim::Snapshot snap;
    world.write_snapshot(snap);
    REQUIRE(snap.players.size() == 2);
    std::int32_t centers = 0;
    std::int32_t trees = 0;
    for (const auto& o : snap.objects) {
        if (o.kind == realms::sim::ObjectKind::Building) {
            ++centers;
            CHECK(o.complete);
            // Clearing: no tree within clear_radius of the centre of the building.
            const TileCoord c{o.origin.x + 1, o.origin.y + 1};
            for (const auto& n : snap.objects) {
                if (n.kind == realms::sim::ObjectKind::Resource && n.type == kTree) {
                    CHECK(std::max(std::abs(n.origin.x - c.x), std::abs(n.origin.y - c.y)) > 7);
                }
            }
        } else if (o.type == kTree) {
            ++trees;
        }
    }
    CHECK(centers == 2);
    CHECK(trees > 100);
    CHECK(snap.entities.size() == 8);
    CHECK(snap.players[0].population == 4);
    CHECK(snap.players[0].population_cap == 5);
    CHECK(snap.players[1].stock[kWood] == 200);
    CHECK(all_on_passable_tiles(world));
}

TEST_CASE("Economy: a farm placed already finished gives food from the start") {
    WorldParams p = realms::test::test_world_params(0, 16);
    p.map.bands = {{realms::sim::kElevationRange, 1}};
    World world(p);
    const auto farm = world.spawn_building(0, realms::test::kFarm, {100, 100}, true);
    REQUIRE(farm.has_value());
    world.step();
    realms::sim::Snapshot s;
    world.write_snapshot(s);
    const auto it = std::ranges::find(s.objects, *farm, &realms::sim::SnapshotObject::id);
    REQUIRE(it != s.objects.end());
    CHECK(it->amount == p.building_types[realms::test::kFarm].farm_food);
    CHECK(realms::sim::EconomySystem::can_gather(world.registry(), static_cast<entt::entity>(*farm), 0));
}
