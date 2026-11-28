// Road tests (C4): units walk on them, the enemy too; finished, they speed up
// the march and remove the penalty for leaving flat ground, so the cart gains
// much more; under construction they do not; nobody attacks them on their own initiative.

#include <algorithm>
#include <cstdint>
#include <vector>

#include <doctest/doctest.h>

#include "sim/world.hpp"
#include "test_helpers.hpp"

using realms::sim::TileCoord;
using realms::sim::World;
using realms::sim::WorldParams;
using namespace realms::test;

namespace {

struct RoadSetup {
    WorldParams params = test_world_params(0, 16);
    realms::sim::BuildingTypeId road = 0;

    RoadSetup() {
        params.map.bands = {{realms::sim::kElevationRange, 1}};
        params.demo.player = 1;
        realms::sim::BuildingType r = params.building_types[kHouse];
        r.size = 1;
        r.population = 0;
        r.road_speed_percent = 125;
        r.material = realms::sim::Material::Stone;
        road = static_cast<realms::sim::BuildingTypeId>(params.building_types.size());
        params.building_types.push_back(r);
    }
};

// Ticks a unit of the given type takes from (17, 24) to (30, 24), with or without a road.
int travel(RoadSetup s, realms::sim::UnitTypeId type, bool with_road, bool complete = true,
           realms::sim::PlayerId road_owner = 0) {
    World w(s.params);
    if (with_road) {
        for (std::int32_t x = 16; x <= 31; ++x) {
            REQUIRE(w.spawn_building(road_owner, s.road, {x, 24}, complete).has_value());
        }
    }
    const auto u = w.spawn_unit(0, type, {17, 24});
    w.issue(move_order(w.tick(), {u}, {30, 24}));
    for (int t = 0; t < 6000; ++t) {
        w.step();
        if (realms::sim::tile_of(w.registry().get<realms::sim::Position>(static_cast<entt::entity>(u))) ==
            TileCoord{30, 24}) {
            return t;
        }
    }
    return 6000;
}

}  // namespace

TEST_CASE("Roads: units walk on them and go faster; under construction, not") {
    RoadSetup s;
    const int grass = travel(s, kSoldier, false);
    const int road = travel(s, kSoldier, true);
    REQUIRE(grass < 6000);
    CHECK(road < grass * 9 / 10);
    CHECK(travel(s, kSoldier, true, false) >= grass - 2);  // foundations: like grass
    // The enemy uses them too.
    CHECK(travel(s, kSoldier, true, true, 1) == road);
}

TEST_CASE("Roads: the cart, which gets stuck off flat ground, is the one that gains most") {
    RoadSetup s;
    s.params.movement.speed_percent_by_terrain = {100, 60, 100};  // the whole map is "forest"
    s.params.unit_types[kSoldier].rough_speed_percent = 50;       // the soldier plays the cart
    const int cart_off = travel(s, kSoldier, false);
    const int cart_on = travel(s, kSoldier, true);
    const int foot_off = travel(s, kArcher, false);
    const int foot_on = travel(s, kArcher, true);
    REQUIRE(cart_off < 6000);
    // The cart goes from 30 % to 125 %; the archer, from 60 % to 125 %.
    CHECK(cart_off * 10 > cart_on * 35);
    CHECK(foot_off * 10 < foot_on * 25);
}

TEST_CASE("Roads: troops do not attack an enemy road on their own initiative") {
    RoadSetup s;
    World w(s.params);
    w.spawn_building(1, s.road, {31, 30}, true);
    const auto soldier = w.spawn_unit(0, kSoldier, {30, 30});
    for (int t = 0; t < 100; ++t) {
        w.step();
    }
    CHECK(w.registry().get<realms::sim::Combatant>(static_cast<entt::entity>(soldier)).target ==
          entt::entity{entt::null});
}

TEST_CASE("Roads: pathfinding turns towards one if it gets there sooner along it") {
    // From (17, 24) to (60, 24) over the grass, or going down to a road in row 26 that crosses
    // three sectors: along the road there are more tiles but one gets there sooner.
    RoadSetup s;
    const auto run = [&](bool with_road, std::vector<std::uint8_t>& on_road) {
        World w(s.params);
        if (with_road) {
            for (std::int32_t x = 18; x <= 59; ++x) {
                REQUIRE(w.spawn_building(0, s.road, {x, 26}, true).has_value());
            }
        }
        const auto u = w.spawn_unit(0, kSoldier, {17, 24});
        w.issue(move_order(w.tick(), {u}, {60, 24}));
        on_road.assign(64, 0);
        for (int t = 0; t < 6000; ++t) {
            w.step();
            const TileCoord at =
                realms::sim::tile_of(w.registry().get<realms::sim::Position>(static_cast<entt::entity>(u)));
            if (at.y == 26 && at.x >= 18 && at.x <= 59) {
                on_road[static_cast<std::size_t>(at.x)] = 1;
            }
            if (at == TileCoord{60, 24}) {
                return t;
            }
        }
        return 6000;
    };
    std::vector<std::uint8_t> visited;
    const int grass = run(false, visited);
    const int road = run(true, visited);
    REQUIRE(grass < 6000);
    // Almost the whole path, not a stretch passing through an HPA* portal.
    CHECK(std::ranges::count(visited, std::uint8_t{1}) >= 34);
    CHECK(road * 100 < grass * 95);
    MESSAGE("over the grass " << grass << " ticks, along the road " << road);
}
