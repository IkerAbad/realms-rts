// Regression test of the simulation: fixed seed, fixed number of ticks, hash
// of the final state fixed in the code. If the hash changes without the design having
// been touched, it is a determinism bug. If the design change is intentional,
// kExpectedHash is updated in the same commit and explained in the message.
//
// The CI runs this test with MSVC, clang-cl, Clang and GCC: the same hash on all
// four shows that the simulation is bit-for-bit identical across compilers.

#include <algorithm>
#include <cstdint>
#include <format>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "sim/world.hpp"
#include "test_helpers.hpp"

using realms::sim::World;
using realms::test::test_world_params;

namespace {

// 1 minute of play at 20 Hz with orders that exercise flow fields, HPA* and avoidance.
constexpr int kTicks = 1'200;

void run_script(World& world) {
    const auto ids = realms::test::all_unit_ids(world);
    const std::vector<std::uint32_t> first_half(ids.begin(), ids.begin() + static_cast<std::ptrdiff_t>(ids.size() / 2));
    const std::vector<std::uint32_t> second_half(ids.begin() + static_cast<std::ptrdiff_t>(ids.size() / 2), ids.end());
    const std::vector<std::uint32_t> four(ids.begin(), ids.begin() + 4);
    world.issue(realms::test::move_order(10, ids, {170, 90}));
    world.issue(realms::test::move_order(500, first_half, {100, 160}));
    world.issue(realms::test::move_order(500, second_half, {160, 120}));
    world.issue(realms::test::move_order(900, four, {40, 210}));
    for (int i = 0; i < kTicks; ++i) {
        world.step();
    }
}

}  // namespace

TEST_CASE("Regression: state hash after 1 200 ticks with 500 units moving") {
    // 500 and not 1000 so that the test fits in ~20 s in Debug; the realms_bench bench
    // covers 1000 and 2000 units in Release.
    World world(test_world_params(500, 64));
    run_script(world);
    constexpr std::uint64_t kExpectedHash = 0x9fe76ed64dc482c0ULL;
    INFO(std::format("hash obtained: 0x{:016x}", world.state_hash()));
    CHECK(world.state_hash() == kExpectedHash);
}

namespace {

// Two-player match with full setup (forests, resources, villagers) and an
// economic script: gathering of four resources, training with a pause for population,
// construction of a house and a store, felling that changes the pathfinding.
realms::sim::WorldParams economy_params() {
    using namespace realms::test;
    realms::sim::WorldParams p = test_world_params(0, 16);
    p.setup.seed = 21;
    p.setup.starts = {{60, 60}, {196, 196}};
    p.setup.start_search_radius = 60;
    p.setup.min_start_region_tiles = 2000;
    p.setup.start_building = kCenter;
    p.setup.start_unit = kVillager;
    p.setup.start_units = 5;
    p.setup.start_stock = stock(300, 200, 100, 100);
    p.setup.near_start = {{kGoldMine, 1, 6, 10}, {kBerries, 6, 4, 7}, {kTree, 12, 8, 12}};
    p.setup.forest_terrain = 2;
    p.setup.tree_type = kTree;
    p.setup.tree_density_permille = 300;
    p.setup.clear_radius = 7;
    return p;
}

// Object of the requested type nearest (by snapshot index) to the player's first
// building; in integers.
std::uint32_t nearest_object(const realms::sim::Snapshot& snap, realms::sim::PlayerId player,
                             realms::sim::ObjectKind kind, std::uint8_t type) {
    realms::sim::TileCoord home{};
    for (const auto& o : snap.objects) {
        if (o.kind == realms::sim::ObjectKind::Building && o.owner == player) {
            home = o.origin;
            break;
        }
    }
    std::uint32_t best = realms::sim::kNoObject;
    std::int32_t best_d = 1 << 30;
    for (const auto& o : snap.objects) {
        if (o.kind == kind && o.type == type) {
            const std::int32_t d = realms::sim::octile_distance(home, o.origin);
            if (d < best_d) {
                best_d = d;
                best = o.id;
            }
        }
    }
    return best;
}

void run_economy_script(World& world, std::int32_t ticks) {
    using namespace realms::test;
    realms::sim::Snapshot snap;
    world.write_snapshot(snap);
    for (realms::sim::PlayerId player = 0; player < 2; ++player) {
        std::vector<std::uint32_t> units;
        std::uint32_t center = realms::sim::kNoObject;
        realms::sim::TileCoord center_origin{};
        for (const auto& e : snap.entities) {
            if (e.owner == player) {
                units.push_back(e.id);
            }
        }
        for (const auto& o : snap.objects) {
            if (o.kind == realms::sim::ObjectKind::Building && o.owner == player) {
                center = o.id;
                center_origin = o.origin;
            }
        }
        REQUIRE(units.size() == 5);
        auto order = [&](realms::sim::Tick tick, realms::sim::CommandType type, std::vector<std::uint32_t> who,
                         std::uint32_t object) {
            realms::sim::Command c;
            c.tick = tick;
            c.player = player;
            c.type = type;
            c.units = std::move(who);
            c.object = object;
            return c;
        };
        const auto tree = nearest_object(snap, player, realms::sim::ObjectKind::Resource, kTree);
        const auto gold = nearest_object(snap, player, realms::sim::ObjectKind::Resource, kGoldMine);
        const auto berries = nearest_object(snap, player, realms::sim::ObjectKind::Resource, kBerries);
        world.issue(order(1, realms::sim::CommandType::Gather, {units[0], units[1], units[2]}, tree));
        world.issue(order(1, realms::sim::CommandType::Gather, {units[3]}, gold));
        world.issue(order(1, realms::sim::CommandType::Gather, {units[4]}, berries));
        for (std::int32_t i = 0; i < 3; ++i) {  // the third one waits for the house
            auto train = order(1, realms::sim::CommandType::Train, {}, center);
            train.kind = kVillager;
            world.issue(train);
        }
        // 2x2 house leaving a free row above the town centre (inside the clearing).
        auto house = order(300, realms::sim::CommandType::Place, {units[4]}, realms::sim::kNoObject);
        house.kind = kHouse;
        house.target = {center_origin.x, center_origin.y - 3};
        world.issue(house);
    }
    for (std::int32_t i = 0; i < ticks; ++i) {
        world.step();
    }
}

}  // namespace

TEST_CASE("Regression: state hash of a 1 500-tick economic match") {
    World world(economy_params());
    run_economy_script(world, 1'500);
    realms::sim::Snapshot snap;
    world.write_snapshot(snap);
    for (std::size_t p = 0; p < snap.players.size(); ++p) {
        const auto& ps = snap.players[p];
        MESSAGE("player " << p << ": food " << ps.stock[0] << ", wood " << ps.stock[1] << ", stone "
                           << ps.stock[2] << ", gold " << ps.stock[3] << ", population " << ps.population << "/"
                           << ps.population_cap);
    }
    // Both houses are built (cap 10) and each player trains their 3 villagers.
    CHECK(snap.players[0].population_cap == 10);
    CHECK(snap.players[1].population == 8);
    constexpr std::uint64_t kExpectedHash = 0x10ae319b8f10cda6ULL;
    INFO(std::format("hash obtained: 0x{:016x}", world.state_hash()));
    CHECK(world.state_hash() == kExpectedHash);
}

TEST_CASE("Determinism: two economic matches match tick by tick") {
    World a(economy_params());
    World b(economy_params());
    run_economy_script(a, 0);
    run_economy_script(b, 0);
    for (int i = 0; i < 400; ++i) {
        a.step();
        b.step();
        REQUIRE(a.state_hash() == b.state_hash());
    }
}

TEST_CASE("Determinism: two worlds with the same orders match tick by tick") {
    World a(test_world_params(300, 32));
    World b(test_world_params(300, 32));
    const auto ids = realms::test::all_unit_ids(a);
    a.issue(realms::test::move_order(0, ids, {150, 100}));
    b.issue(realms::test::move_order(0, ids, {150, 100}));
    for (int i = 0; i < 300; ++i) {
        a.step();
        b.step();
        REQUIRE(a.state_hash() == b.state_hash());
    }
}

TEST_CASE("Determinism: another unit seed or another map seed gives another state") {
    auto other_demo = test_world_params(100, 32);
    other_demo.demo.seed += 1;
    auto other_map = test_world_params(100, 32);
    other_map.map.seed += 1;
    const World base(test_world_params(100, 32));
    CHECK(base.state_hash() != World(other_demo).state_hash());
    CHECK(base.state_hash() != World(other_map).state_hash());
}

TEST_CASE("Spawning: units are born on passable and distinct tiles") {
    const World world(test_world_params());
    realms::sim::Snapshot snap;
    world.write_snapshot(snap);
    REQUIRE(snap.entities.size() == 1000);
    std::vector<std::pair<std::int32_t, std::int32_t>> tiles;
    for (const auto& e : snap.entities) {
        const realms::sim::TileCoord t{e.pos.x.floor_to_int(), e.pos.y.floor_to_int()};
        CHECK(world.movement().grid().passable(t));
        tiles.emplace_back(t.x, t.y);
    }
    std::ranges::sort(tiles);
    CHECK(std::ranges::adjacent_find(tiles) == tiles.end());
}

TEST_CASE("Snapshot: it shares the map without copying it") {
    World world(test_world_params(10, 16));
    realms::sim::Snapshot a;
    realms::sim::Snapshot b;
    world.write_snapshot(a);
    world.step();
    world.write_snapshot(b);
    REQUIRE(a.map.get() != nullptr);  // get(): doctest cannot print shared_ptr with MSVC's STL
    CHECK(a.map.get() == b.map.get());
    CHECK(a.map.get() == &world.map());
}
