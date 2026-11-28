// Terrain in combat tests (B2): height lengthens the shot and makes it more harmful
// downhill (and the reverse uphill); the forest covers from arrows; the terrain
// slows the march, and the cart more; the charge only counts after a run and on firm
// flat ground; disabled, nothing changes.

#include <cstdint>
#include <vector>

#include <doctest/doctest.h>

#include "sim/combat.hpp"
#include "sim/world.hpp"
#include "test_helpers.hpp"

using realms::sim::Command;
using realms::sim::CommandType;
using realms::sim::Fixed;
using realms::sim::Stance;
using realms::sim::TileCoord;
using realms::sim::World;
using realms::sim::WorldParams;
using namespace realms::test;

namespace {

// The whole map is plain (terrain 1); the height still varies, but it does not count
// (max_levels = 0) unless the test asks for it.
WorldParams terrain_params() {
    WorldParams p = test_world_params(0, 16);
    p.map.bands = {{realms::sim::kElevationRange, 1}};
    p.demo.player = 1;
    auto& t = p.combat.terrain;
    t.enabled = true;
    t.range_per_level = Fixed::from_ratio(1, 2);
    t.max_levels = 0;
    t.ranged_percent_per_level = 10;
    t.melee_percent_per_level = 0;
    t.charge_run_ticks = 20;
    t.arrow_cover_percent_by_terrain = {100, 100, 100};
    t.charge_by_terrain = {0, 1, 1};
    return p;
}

entt::entity ent(std::uint32_t id) {
    return static_cast<entt::entity>(id);
}

Command attack(realms::sim::PlayerId player, std::uint32_t unit, std::uint32_t target) {
    Command c;
    c.type = CommandType::Attack;
    c.player = player;
    c.units = {unit};
    c.object = target;
    return c;
}

void hold_ground(World& w, realms::sim::PlayerId player, std::vector<std::uint32_t> units) {
    Command c;
    c.type = CommandType::SetStance;
    c.player = player;
    c.units = std::move(units);
    c.kind = static_cast<std::uint8_t>(Stance::HoldGround);
    w.issue(c);
}

std::int32_t hp(const World& w, std::uint32_t id) {
    return w.registry().get<realms::sim::Health>(ent(id)).hp;
}

// Damage of the first blow of a soldier (which charges at 300 %) to a villager that does not
// defend itself, starting at the given distance.
std::int32_t first_blow(WorldParams p, std::int32_t start_gap) {
    p.unit_types[kSoldier].charge_percent = 300;
    p.unit_types[kVillager].combat.hp = 400;
    World w(p);
    const auto soldier = w.spawn_unit(0, kSoldier, {30, 30});
    const auto villager = w.spawn_unit(1, kVillager, {30 + start_gap, 30});
    w.issue(attack(0, soldier, villager));
    const std::int32_t full = hp(w, villager);
    for (int t = 0; t < 600 && hp(w, villager) == full; ++t) {
        w.step();
    }
    return full - hp(w, villager);
}

}  // namespace

TEST_CASE("Terrain: height lengthens the shot downhill and shortens it uphill, not below half") {
    const Fixed range = Fixed::from_int(4);
    const Fixed per = Fixed::from_ratio(1, 2);
    CHECK(realms::sim::slope_range(range, per, 0) == range);
    CHECK(realms::sim::slope_range(range, per, 2) == Fixed::from_int(5));
    CHECK(realms::sim::slope_range(range, per, -2) == Fixed::from_int(3));
    CHECK(realms::sim::slope_range(range, per, -10) == Fixed::from_int(2));  // half, at most
}

TEST_CASE("Terrain: height adds damage downhill and takes it away uphill") {
    CHECK(realms::sim::slope_percent(100, 10, 0) == 100);
    CHECK(realms::sim::slope_percent(100, 10, 3) == 130);
    CHECK(realms::sim::slope_percent(100, 10, -3) == 70);
    CHECK(realms::sim::slope_percent(100, 50, -5) == 0);  // never negative
}

TEST_CASE("Terrain: among trees arrows do half") {
    const auto damage_taken = [](std::int32_t cover) {
        WorldParams p = terrain_params();
        p.combat.terrain.arrow_cover_percent_by_terrain = {100, cover, 100};
        p.unit_types[kSoldier].combat.hp = 400;
        World w(p);
        const auto archer = w.spawn_unit(0, kArcher, {30, 30});
        const auto soldier = w.spawn_unit(1, kSoldier, {33, 30});
        hold_ground(w, 0, {archer});
        hold_ground(w, 1, {soldier});
        w.issue(attack(0, archer, soldier));
        for (int t = 0; t < 400; ++t) {
            w.step();
        }
        return w.registry().get<realms::sim::Health>(ent(soldier)).max_hp - hp(w, soldier);
    };
    const std::int32_t open = damage_taken(100);
    const std::int32_t forest = damage_taken(50);
    REQUIRE(open > 0);
    CHECK(forest * 10 <= open * 6);  // at most 60 % (the class bonus is not covered)
    CHECK(forest > 0);
}

TEST_CASE("Terrain: the terrain slows the march, and the cart even more off flat ground") {
    WorldParams p = terrain_params();
    p.unit_types[kSoldier].rough_speed_percent = 50;  // like a cart
    const auto ticks_to_arrive = [&](std::vector<std::int32_t> speeds, realms::sim::UnitTypeId type) {
        WorldParams q = p;
        q.movement.speed_percent_by_terrain = std::move(speeds);
        World w(q);
        const auto u = w.spawn_unit(0, type, {20, 30});
        w.issue(move_order(w.tick(), {u}, {32, 30}));
        for (int t = 0; t < 5000; ++t) {
            w.step();
            const auto& pos = w.registry().get<realms::sim::Position>(ent(u));
            if (realms::sim::tile_of(pos) == TileCoord{32, 30}) {
                return t;
            }
        }
        return 5000;
    };
    const int flat = ticks_to_arrive({100, 100, 100}, kArcher);
    const int rough = ticks_to_arrive({100, 50, 100}, kArcher);
    const int cart_flat = ticks_to_arrive({100, 100, 100}, kSoldier);
    const int cart_rough = ticks_to_arrive({100, 50, 100}, kSoldier);
    CHECK(rough > flat * 17 / 10);
    CHECK(cart_flat < 5000);
    CHECK(cart_rough > cart_flat * 3);  // 50 % from the terrain x 50 % from the cart
}

TEST_CASE("Terrain: the charge only counts after a run and on firm flat ground") {
    const std::int32_t standing = first_blow(terrain_params(), 1);
    const std::int32_t charging = first_blow(terrain_params(), 6);
    REQUIRE(standing > 0);
    CHECK(charging >= standing * 25 / 10);
    WorldParams soft = terrain_params();
    soft.combat.terrain.charge_by_terrain = {0, 0, 0};  // broken ground: no charge
    CHECK(first_blow(soft, 6) == standing);
}

TEST_CASE("Terrain: disabled, the march and the blow do not change") {
    WorldParams p = terrain_params();
    p.combat.terrain.enabled = false;
    p.movement.speed_percent_by_terrain.clear();
    CHECK(first_blow(p, 6) == first_blow(p, 1));
}
