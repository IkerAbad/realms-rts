// Fog-of-war tests on VisionSystem with a custom map: reach of
// sight, trees that cover and hide, height (more sight from above, ridges that
// cover), night, what is explored staying, and the memory of enemy buildings.

#include <cstdint>
#include <vector>

#include <doctest/doctest.h>

#include "sim/vision.hpp"
#include "test_helpers.hpp"

using realms::sim::Footprint;
using realms::sim::Owner;
using realms::sim::Position;
using realms::sim::TileCoord;
using realms::sim::TileMap;
using realms::sim::VisionParams;
using realms::sim::VisionSystem;
using namespace realms::test;

namespace {

constexpr std::int32_t kSize = 64;
constexpr std::int32_t kSight = 6;  // sight of the test soldier
constexpr realms::sim::NodeTypeId kTreeType = 0;

VisionParams params() {
    VisionParams p;
    p.enabled = true;
    p.interval_ticks = 1;
    p.elevation_sight_per_level = 1;
    p.cover_depth_tiles = 2;
    p.spot_in_cover_tiles = 2;
    p.day_ticks = 1000;
    p.night_ticks = 1000;
    p.twilight_ticks = 0;
    p.night_sight_percent = 50;
    p.start_tick = 0;  // daytime at tick 0
    return p;
}

struct Fixture {
    TileMap map{kSize, kSize};
    entt::registry registry;
    std::vector<realms::sim::UnitType> units = test_unit_types();
    std::vector<realms::sim::BuildingType> buildings = test_building_types();
    std::vector<realms::sim::ResourceNodeType> nodes{{realms::sim::Resource::Wood, 100, 1, true}};

    Fixture() { units[kSoldier].combat.sight_tiles = kSight; }

    VisionSystem vision(const VisionParams& p = params()) { return {p, map, units, buildings, nodes, 2}; }

    entt::entity unit(realms::sim::PlayerId owner, TileCoord t) {
        const auto e = registry.create();
        registry.emplace<realms::sim::Unit>(e, kSoldier, units[kSoldier].radius, units[kSoldier].speed);
        registry.emplace<Position>(e, realms::sim::Fixed::from_int(t.x) + realms::sim::Fixed::from_ratio(1, 2),
                                   realms::sim::Fixed::from_int(t.y) + realms::sim::Fixed::from_ratio(1, 2));
        registry.emplace<Owner>(e, owner);
        return e;
    }

    void tree(TileCoord t) {
        const auto e = registry.create();
        registry.emplace<Footprint>(e, t, 1);
        registry.emplace<realms::sim::ResourceNode>(e, kTreeType, realms::sim::Resource::Wood, 100);
    }

    entt::entity building(realms::sim::PlayerId owner, TileCoord origin) {
        const auto e = registry.create();
        registry.emplace<Footprint>(e, origin, 2);
        realms::sim::Building b;
        b.type = kHouse;
        b.complete = true;
        registry.emplace<realms::sim::Building>(e, b);
        registry.emplace<Owner>(e, owner);
        registry.emplace<realms::sim::Health>(e, 500, 500);
        return e;
    }
};

}  // namespace

TEST_CASE("Vision: without fog everything is seen; with it, only within reach") {
    Fixture f;
    f.unit(0, {20, 20});
    VisionSystem off = f.vision(VisionParams{});
    off.update(f.registry, 0, true);
    CHECK(off.visible(0, {60, 60}));
    VisionSystem v = f.vision();
    v.update(f.registry, 0, true);
    CHECK(v.visible(0, {20, 20}));
    CHECK(v.visible(0, {20 + kSight, 20}));
    CHECK_FALSE(v.visible(0, {20 + kSight + 1, 20}));
    CHECK_FALSE(v.visible(1, {20, 20}));  // the other player sees nothing
    CHECK_FALSE(v.explored(0, {40, 40}));
}

TEST_CASE("Vision: what is explored stays on leaving; what is visible, not") {
    Fixture f;
    const auto e = f.unit(0, {20, 20});
    VisionSystem v = f.vision();
    v.update(f.registry, 0, true);
    f.registry.replace<Position>(e, realms::sim::Fixed::from_int(50), realms::sim::Fixed::from_int(50));
    v.update(f.registry, 1, true);
    CHECK_FALSE(v.visible(0, {20, 20}));
    CHECK(v.explored(0, {20, 20}));
    CHECK(v.visible(0, {50, 50}));
}

TEST_CASE("Vision: trees let a couple of forest tiles be seen and hide whoever is inside") {
    Fixture f;
    f.unit(0, {10, 20});
    for (std::int32_t x = 12; x <= 16; ++x) {
        f.tree({x, 20});
    }
    VisionSystem v = f.vision();
    v.update(f.registry, 0, true);
    CHECK(v.visible(0, {12, 20}));
    CHECK(v.visible(0, {14, 20}));        // 2 tiles of forest ahead
    CHECK_FALSE(v.visible(0, {15, 20}));  // 3: no longer
    // An enemy unit among trees 4 tiles away is not seen; at 2, it is.
    const auto far = f.unit(1, {14, 20});
    const auto close = f.unit(1, {12, 20});
    CHECK_FALSE(v.sees_unit(f.registry, 0, far));
    CHECK(v.sees_unit(f.registry, 0, close));
    // Felling the forest opens up the view.
    std::vector<entt::entity> trees;
    for (const auto e : f.registry.view<realms::sim::ResourceNode>()) {
        trees.push_back(e);
    }
    f.registry.destroy(trees.begin(), trees.end());
    v.update(f.registry, 1, true);
    CHECK(v.visible(0, {15, 20}));
}

TEST_CASE("Vision: from above one sees further and a ridge covers what is behind it") {
    Fixture f;
    // Observer on a level-3 ridge: it sees 3 tiles further downhill.
    f.map.set_elevation({20, 20}, 3);
    f.unit(0, {20, 20});
    VisionSystem v = f.vision();
    v.update(f.registry, 0, true);
    CHECK(v.visible(0, {20 + kSight + 3, 20}));
    CHECK_FALSE(v.visible(0, {20 + kSight + 4, 20}));
    // A crest higher than both ends covers what is behind it.
    Fixture g;
    g.unit(0, {20, 20});
    g.map.set_elevation({22, 20}, 2);
    VisionSystem w = g.vision();
    w.update(g.registry, 0, true);
    CHECK(w.visible(0, {22, 20}));         // the crest itself is seen
    CHECK_FALSE(w.visible(0, {24, 20}));   // behind it, not
}

TEST_CASE("Vision: at night sight drops to half, with a gradual dawn") {
    Fixture f;
    f.unit(0, {20, 20});
    VisionParams p = params();
    p.twilight_ticks = 100;
    VisionSystem v = f.vision(p);
    CHECK(v.daylight_percent(500) == 100);
    CHECK(v.daylight_percent(1500) == 50);
    CHECK(v.daylight_percent(50) == 75);   // half-way through dawn
    CHECK(v.daylight_percent(950) == 75);  // half-way through dusk
    v.update(f.registry, 1500, true);
    CHECK(v.visible(0, {20 + kSight / 2, 20}));
    CHECK_FALSE(v.visible(0, {20 + kSight / 2 + 1, 20}));
}

TEST_CASE("Vision: an enemy building is remembered as it was seen, even if it falls unseen") {
    Fixture f;
    const auto scout = f.unit(0, {20, 20});
    const auto house = f.building(1, {23, 20});
    VisionSystem v = f.vision();
    v.update(f.registry, 0, true);
    REQUIRE(v.memory(0).size() == 1);
    CHECK(v.memory(0)[0].entity == house);
    // The scout leaves and the house falls: it is still remembered.
    f.registry.replace<Position>(scout, realms::sim::Fixed::from_int(55), realms::sim::Fixed::from_int(55));
    f.registry.destroy(house);
    v.update(f.registry, 1, true);
    CHECK(v.memory(0).size() == 1);
    // On seeing the empty site again, it is forgotten.
    f.registry.replace<Position>(scout, realms::sim::Fixed::from_int(20), realms::sim::Fixed::from_int(20));
    v.update(f.registry, 2, true);
    CHECK(v.memory(0).empty());
}
