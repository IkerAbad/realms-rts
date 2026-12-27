#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "sim/fmath.hpp"
#include "sim/world.hpp"
#include "test_helpers.hpp"

using realms::sim::Command;
using realms::sim::CommandType;
using realms::sim::Fixed;
using realms::sim::FVec2;
using realms::sim::MoveGoal;
using realms::sim::Position;
using realms::sim::TileCoord;
using realms::sim::Unit;
using realms::sim::World;
using realms::sim::WorldParams;
using realms::test::all_unit_ids;
using realms::test::move_order;
using realms::test::test_world_params;

namespace {

// A map that is all passable (a single band of plain): predictable geometry.
WorldParams open_field(std::int32_t units, std::int32_t area) {
    WorldParams p = test_world_params(units, area);
    p.map.bands = {{realms::sim::kElevationRange, 1}};
    return p;
}

struct Stats {
    std::int32_t with_goal = 0;
    std::int32_t arrived = 0;
    double max_center_dist = 0.0;   // tiles to the centre of the destination tile
    double mean_center_dist = 0.0;
};

Stats goal_stats(const World& world) {
    Stats s;
    const auto& reg = world.registry();
    for (const auto e : reg.view<const Position, const MoveGoal>()) {
        const auto& p = reg.get<Position>(e);
        const auto& g = reg.get<MoveGoal>(e);
        ++s.with_goal;
        s.arrived += g.arrived ? 1 : 0;
        const FVec2 center{Fixed::from_int(g.tile.x) + Fixed::from_ratio(1, 2),
                           Fixed::from_int(g.tile.y) + Fixed::from_ratio(1, 2)};
        const double d = static_cast<double>(realms::sim::length(center - FVec2{p.x, p.y}).raw()) / 65536.0;
        s.max_center_dist = std::max(s.max_center_dist, d);
        s.mean_center_dist += d;
    }
    if (s.with_goal > 0) {
        s.mean_center_dist /= s.with_goal;
    }
    return s;
}

// Smallest distance between centres relative to the sum of radii (1.0 = touching).
double min_separation_ratio(const World& world) {
    const auto& reg = world.registry();
    std::vector<std::pair<FVec2, Fixed>> units;
    for (const auto e : reg.view<const Position, const Unit>()) {
        const auto& p = reg.get<Position>(e);
        units.push_back({{p.x, p.y}, reg.get<Unit>(e).radius});
    }
    double worst = 1e9;
    for (std::size_t i = 0; i < units.size(); ++i) {
        for (std::size_t j = i + 1; j < units.size(); ++j) {
            const FVec2 d = units[j].first - units[i].first;
            if (d.x > Fixed::from_int(2) || d.x < Fixed::from_int(-2) || d.y > Fixed::from_int(2) ||
                d.y < Fixed::from_int(-2)) {
                continue;
            }
            const double dist = static_cast<double>(realms::sim::length(d).raw());
            const double sum = static_cast<double>((units[i].second + units[j].second).raw());
            worst = std::min(worst, dist / sum);
        }
    }
    return worst;
}

bool all_on_passable_tiles(const World& world) {
    const auto& reg = world.registry();
    for (const auto e : reg.view<const Position>()) {
        const auto& p = reg.get<Position>(e);
        if (!world.movement().grid().passable({p.x.floor_to_int(), p.y.floor_to_int()})) {
            return false;
        }
    }
    return true;
}

}  // namespace

TEST_CASE("Movement: a group of 200 arrives in a cluster with a flow field") {
    World world(open_field(200, 20));
    const auto ids = all_unit_ids(world);
    REQUIRE(ids.size() == 200);
    world.issue(move_order(0, ids, {180, 60}));
    world.step();
    CHECK(world.movement().last_stats().flow_fields_built == 1);
    CHECK(world.movement().last_stats().paths_pending == 0);  // nobody asked for A*

    // ~100 tiles diagonally at 1.2 tiles/s: ~85 s; margin up to 150 s.
    for (int t = 0; t < 3000 && goal_stats(world).arrived < 200; ++t) {
        world.step();
    }
    const Stats s = goal_stats(world);
    MESSAGE("arrived " << s.arrived << " of 200 in " << world.tick() << " ticks; distance to the centre: mean "
                        << s.mean_center_dist << ", maximum " << s.max_center_dist << " tiles");
    CHECK(s.arrived == 200);
    // Ideal: 200 discs of radius 0.3 in perfect hexagonal packing take up a circle
    // of radius ~4.5 tiles, with an average distance to the centre of ~3. Criterion: mean less
    // than twice the ideal and maximum less than three times the ideal radius (those that
    // give up because of a jam stay on the edge).
    CHECK(s.mean_center_dist < 6.0);
    CHECK(s.max_center_dist < 13.5);
}

TEST_CASE("Movement: they never overlap noticeably nor step on blocked tiles") {
    // The centre of the test map is water: the spawn area of 64 tiles reaches land.
    World world(test_world_params(300, 64));
    const auto ids = all_unit_ids(world);
    REQUIRE(ids.size() == 300);
    world.issue(move_order(0, ids, {40, 200}));
    double worst = 1e9;
    for (int t = 0; t < 600; ++t) {
        world.step();
        REQUIRE(all_on_passable_tiles(world));
        if (t % 20 == 0) {
            worst = std::min(worst, min_separation_ratio(world));
        }
    }
    MESSAGE("minimum separation observed: " << worst << " x (sum of radii)");
    // Jacobi separation corrects every tick; a small residual overlap is normal.
    CHECK(worst > 0.6);
}

TEST_CASE("Movement: two groups crossing head-on do not block each other") {
    // 100 units in a 12-tile square: they split into two halves, each one
    // to one end, and then the destinations are swapped so that they cross head-on.
    World w2(open_field(100, 12));
    const auto ids = all_unit_ids(w2);
    std::vector<std::uint32_t> a(ids.begin(), ids.begin() + 50);
    std::vector<std::uint32_t> b(ids.begin() + 50, ids.end());
    w2.issue(move_order(0, a, {128, 100}));
    w2.issue(move_order(0, b, {128, 156}));
    w2.step();
    w2.issue(move_order(1, a, {128, 156}));
    w2.issue(move_order(1, b, {128, 100}));
    for (int t = 0; t < 2400 && goal_stats(w2).arrived < 100; ++t) {
        w2.step();
    }
    const Stats s = goal_stats(w2);
    MESSAGE("crossing: arrived " << s.arrived << " of 100 in " << w2.tick() << " ticks");
    CHECK(s.arrived == 100);
}

TEST_CASE("Movement: separate units use HPA* and go around the water") {
    World world(test_world_params(4, 64));
    const auto ids = all_unit_ids(world);
    REQUIRE(ids.size() == 4);
    world.issue(move_order(0, ids, {30, 220}));
    world.step();
    CHECK(world.movement().last_stats().flow_fields_built == 0);
    for (int t = 0; t < 6000 && goal_stats(world).arrived < 4; ++t) {
        world.step();
        REQUIRE(all_on_passable_tiles(world));
    }
    CHECK(goal_stats(world).arrived == 4);
}

TEST_CASE("Movement: an unreachable destination is replaced by the nearest reachable tile") {
    World world(test_world_params(1, 64));
    const auto ids = all_unit_ids(world);
    REQUIRE(ids.size() == 1);
    // Look for a water tile (not passable) on the test map.
    TileCoord water{-1, -1};
    for (std::int32_t y = 0; y < 256 && water.x < 0; ++y) {
        for (std::int32_t x = 0; x < 256; ++x) {
            if (!world.movement().grid().passable({x, y})) {
                water = {x, y};
                break;
            }
        }
    }
    REQUIRE(water.x >= 0);
    world.issue(move_order(0, ids, water));
    world.step();
    const auto* goal = world.registry().try_get<MoveGoal>(static_cast<entt::entity>(ids[0]));
    if (goal != nullptr) {  // there may be no reachable tile within the radius if it is a distant lake
        CHECK(world.movement().grid().passable(goal->tile));
        CHECK_FALSE(goal->tile == water);
    }
}

TEST_CASE("Movement: the budget spreads the searches across ticks and Stop stops") {
    WorldParams p = test_world_params(40, 64);
    p.movement.path_node_budget_per_tick = 300;  // ~1 search per tick
    p.movement.flow_field_min_group = 1000;      // obliga a A* individual
    World world(p);
    const auto ids = all_unit_ids(world);
    world.issue(move_order(0, ids, {200, 60}));
    world.step();
    CHECK(world.movement().last_stats().paths_pending > 10);
    for (int t = 0; t < 200; ++t) {
        world.step();
    }
    CHECK(world.movement().last_stats().paths_pending == 0);

    Command stop;
    stop.tick = world.tick();
    stop.type = CommandType::Stop;
    stop.units = ids;
    world.issue(stop);
    world.step();
    world.step();
    CHECK(goal_stats(world).with_goal == 0);
}

TEST_CASE("Movement: an order with no reachable destination stops the unit instead of leaving it on its old order") {
    WorldParams p = test_world_params(0, 16);
    p.map.bands = {{realms::sim::kElevationRange, 1}};
    World world(p);
    const auto unit = world.spawn_unit(0, realms::test::kSoldier, {100, 100});
    // A 2x2-tile pocket closed off by houses.
    for (const TileCoord o : {TileCoord{98, 98}, TileCoord{100, 98}, TileCoord{102, 98}, TileCoord{98, 100},
                              TileCoord{102, 100}, TileCoord{98, 102}, TileCoord{100, 102}, TileCoord{102, 102}}) {
        REQUIRE(world.spawn_building(0, realms::test::kHouse, o, true).has_value());
    }
    world.step();
    world.issue(move_order(world.tick(), {unit}, {101, 101}));  // reachable, inside the pocket
    world.step();
    REQUIRE(world.registry().all_of<MoveGoal>(static_cast<entt::entity>(unit)));
    world.issue(move_order(world.tick(), {unit}, {200, 200}));  // outside: unreachable
    world.step();
    CHECK_FALSE(world.registry().all_of<MoveGoal>(static_cast<entt::entity>(unit)));
}

TEST_CASE("Movement: those waiting for a path from the planner do not give up before moving") {
    WorldParams p = test_world_params(0, 16);
    p.map.bands = {{realms::sim::kElevationRange, 1}};
    p.movement.path_node_budget_per_tick = 1;  // one path per tick: a long queue
    p.movement.stuck_arrive_ticks = 2;         // give up after 8 ticks stuck
    World world(p);
    std::vector<std::uint32_t> units;
    for (std::int32_t i = 0; i < 20; ++i) {
        units.push_back(world.spawn_unit(0, realms::test::kSoldier, {60, 40 + 3 * i}));
    }
    world.step();
    // Separate orders (one per unit): each one needs its own HPA* path.
    for (std::size_t i = 0; i < units.size(); ++i) {
        world.issue(move_order(world.tick(), {units[i]}, {120, 40 + 3 * static_cast<std::int32_t>(i)}));
    }
    for (int t = 0; t < 400; ++t) {
        world.step();
    }
    for (const std::uint32_t u : units) {
        INFO("unit " << u);
        CHECK(world.registry().get<Position>(static_cast<entt::entity>(u)).x.floor_to_int() >= 70);
    }
}

TEST_CASE("Movement: on arriving it does not keep the path") {
    WorldParams p = test_world_params(0, 16);
    p.map.bands = {{realms::sim::kElevationRange, 1}};
    World world(p);
    const auto unit = world.spawn_unit(0, realms::test::kSoldier, {100, 100});
    world.step();
    world.issue(move_order(world.tick(), {unit}, {110, 104}));
    for (int t = 0; t < 400; ++t) {
        world.step();
    }
    const auto e = static_cast<entt::entity>(unit);
    REQUIRE(world.registry().all_of<MoveGoal>(e));
    CHECK(world.registry().get<MoveGoal>(e).arrived);
    CHECK_FALSE(world.registry().all_of<realms::sim::PathFollow>(e));
}

TEST_CASE("Movement: two groups crossing head-on on a one-tile bridge both get through") {
    // 48x24: water in columns 20..27 except row 12, the bridge (8 tiles long,
    // one wide). Six soldiers go from the west bank to the east and six from the east to the
    // west, all of the same owner: head-on on the bridge, someone has to let the others pass.
    WorldParams p = test_world_params(0);
    p.movement.pass_friends_after_ticks = 20;  // those of data/config/engine.toml
    p.movement.pass_friends_ticks = 40;
    p.scenario.width = 48;
    p.scenario.height = 24;
    p.scenario.players = 1;
    p.scenario.terrain.assign(48 * 24, 1);
    p.scenario.elevation.assign(48 * 24, 0);
    for (std::int32_t y = 0; y < 24; ++y) {
        for (std::int32_t x = 20; x <= 27; ++x) {
            if (y != 12) {
                p.scenario.terrain[static_cast<std::size_t>(y * 48 + x)] = 0;
            }
        }
    }
    World world(p);
    std::vector<std::uint32_t> west;
    std::vector<std::uint32_t> east;
    for (std::int32_t i = 0; i < 6; ++i) {
        west.push_back(world.spawn_unit(0, realms::test::kSoldier, {14 + i % 2, 10 + i / 2 * 2}));
        east.push_back(world.spawn_unit(0, realms::test::kSoldier, {33 - i % 2, 10 + i / 2 * 2}));
    }
    world.issue(move_order(world.tick(), west, {40, 12}));
    world.issue(move_order(world.tick(), east, {6, 12}));
    const auto crossed = [&] {
        int n = 0;
        for (const auto id : west) {
            n += world.registry().get<Position>(static_cast<entt::entity>(id)).x > Fixed::from_int(28) ? 1 : 0;
        }
        for (const auto id : east) {
            n += world.registry().get<Position>(static_cast<entt::entity>(id)).x < Fixed::from_int(20) ? 1 : 0;
        }
        return n;
    };
    int t = 0;
    for (; t < 3000 && crossed() < 12; ++t) {
        world.step();
        REQUIRE(all_on_passable_tiles(world));
    }
    MESSAGE("cruzaron ", crossed(), " of 12 in ", t, " ticks");
    CHECK(crossed() == 12);
}
