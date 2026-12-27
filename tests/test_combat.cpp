// Combat tests (M4): damage formula, simultaneous death, projectiles that can be
// dodged, levels and heroes with an aura, stances, attack-move, destruction of
// buildings with pathfinding update, and determinism.

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <vector>

#include <doctest/doctest.h>

#include "sim/combat.hpp"
#include "sim/path/grid.hpp"
#include "sim/path/hpa.hpp"
#include "sim/world.hpp"
#include "test_helpers.hpp"

using realms::sim::Combatant;
using realms::sim::Command;
using realms::sim::CommandType;
using realms::sim::GridSearch;
using realms::sim::Health;
using realms::sim::HpaGraph;
using realms::sim::Position;
using realms::sim::TileCoord;
using realms::sim::World;
using realms::sim::WorldParams;
using realms::test::kArcher;
using realms::test::kCenter;
using realms::test::kSoldier;
using realms::test::kVillager;

namespace {

WorldParams open_field() {
    WorldParams p = realms::test::test_world_params(0, 16);
    p.map.bands = {{realms::sim::kElevationRange, 1}};
    p.demo.player = 1;  // two players (no demonstration units: count = 0)
    return p;
}

entt::entity ent(std::uint32_t id) {
    return static_cast<entt::entity>(id);
}

Command order(CommandType type, realms::sim::PlayerId player, std::vector<std::uint32_t> units,
              std::uint32_t object = realms::sim::kNoObject) {
    Command c;
    c.type = type;
    c.player = player;
    c.units = std::move(units);
    c.object = object;
    return c;
}

bool alive(const World& w, std::uint32_t id) {
    return w.registry().valid(ent(id));
}

std::int32_t hp(const World& w, std::uint32_t id) {
    return w.registry().get<Health>(ent(id)).hp;
}

}  // namespace

TEST_CASE("Combat: the damage formula subtracts armour by type, adds bonus and never goes below 1") {
    World world(open_field());
    const auto soldier = world.spawn_unit(0, kSoldier, {100, 100});
    const auto archer = world.spawn_unit(0, kArcher, {100, 104});
    const auto villager = world.spawn_unit(1, kVillager, {110, 100});
    const auto enemy_soldier = world.spawn_unit(1, kSoldier, {110, 104});
    const auto house = world.spawn_building(1, realms::test::kHouse, {120, 120}, true);
    REQUIRE(house);
    (void)soldier;
    (void)archer;
    const auto& reg = world.registry();
    const auto& cb = world.combat();
    // A soldier with 5 melee against a soldier with armour 1: 4.
    CHECK(cb.damage(kSoldier, 0, 100, reg, ent(enemy_soldier)) == 4);
    // Against an unarmoured villager: 5.
    CHECK(cb.damage(kSoldier, 0, 100, reg, ent(villager)) == 5);
    // Archer 4 pierce + 1 bonus against infantry.
    CHECK(cb.damage(kArcher, 0, 100, reg, ent(enemy_soldier)) == 5);
    // Against the house (armour 3/8): 5-3 = 2 melee; 4-8 < 0 -> minimum 1.
    CHECK(cb.damage(kSoldier, 0, 100, reg, ent(*house)) == 2);
    CHECK(cb.damage(kArcher, 0, 100, reg, ent(*house)) == 1);
    CHECK(cb.damage(kVillager, 0, 100, reg, ent(*house)) == 1);
    // Attack percentage (level/aura): 5 * 150 % = 7 -> 7 - 1 = 6.
    CHECK(cb.damage(kSoldier, 0, 150, reg, ent(enemy_soldier)) == 6);
}

TEST_CASE("Combat: two equal soldiers attacking each other die in the same tick") {
    World world(open_field());
    // At 0.55 tiles between centres: edges at 0.05 < reach 0.15.
    const auto a = world.spawn_unit(0, kSoldier, {100, 100});
    const auto b = world.spawn_unit(1, kSoldier, {100, 100});
    // Same tile centre: they separate in x; it is enough that they are within reach.
    world.issue(order(CommandType::Attack, 0, {a}, b));
    world.issue(order(CommandType::Attack, 1, {b}, a));
    // They strike in the same tick and level up at the same time: health is identical in every
    // tick and both die in the same one, regardless of which one is processed first.
    std::int32_t ticks = 0;
    while (alive(world, a) && alive(world, b) && ticks < 2000) {
        REQUIRE(hp(world, a) == hp(world, b));
        world.step();
        ++ticks;
    }
    MESSAGE("duel resolved in " << ticks << " ticks");
    CHECK_FALSE(alive(world, a));
    CHECK_FALSE(alive(world, b));
    CHECK(world.combat().last_stats().kills == 2);
}

TEST_CASE("Combat: a projectile hits a still target and is dodged by moving") {
    auto shoot = [](bool target_moves) {
        World world(open_field());
        const auto archer = world.spawn_unit(0, kArcher, {100, 100});
        const auto target = world.spawn_unit(1, kSoldier, {100, 104});
        world.issue(order(CommandType::Attack, 0, {archer}, target));
        if (target_moves) {
            // It crosses perpendicular to the line of fire at 1.2 tiles/s.
            Command run = order(CommandType::Move, 1, {target});
            run.target = {130, 104};
            world.issue(run);
        }
        std::int32_t hit = 0;
        std::int32_t missed = 0;
        std::int32_t fired = 0;
        // Flight of ~4 tiles at 0.35 per tick: it lands at tick 12; the reload is 20.
        for (int t = 0; t < 15; ++t) {
            world.step();
            fired += world.combat().last_stats().projectiles_fired;
            hit += world.combat().last_stats().projectiles_hit;
            missed += world.combat().last_stats().projectiles_missed;
        }
        return std::array<std::int32_t, 3>{fired, hit, missed};
    };
    const auto still = shoot(false);
    CHECK(still[0] == 1);
    CHECK(still[1] == 1);
    CHECK(still[2] == 0);
    const auto moving = shoot(true);
    CHECK(moving[0] == 1);
    CHECK(moving[1] == 0);
    CHECK(moving[2] == 1);
}

TEST_CASE("Combat: experience levels up, gives health and at the last level makes a hero with an aura") {
    World world(open_field());
    const auto soldier = world.spawn_unit(0, kSoldier, {100, 100});
    const auto victim = world.spawn_unit(1, kVillager, {100, 100});
    world.issue(order(CommandType::Attack, 0, {soldier}, victim));
    // Villager: 25 health. Blows of 5 (levels 0 and 1: 5 * 110 % = 5) and, from level 2
    // (20 experience), of 6: 5 + 5 + 5 + 5 + 6 = 26 damage in ticks 0..80, + 20 for the kill.
    for (int t = 0; t < 81 && alive(world, victim); ++t) {
        world.step();
    }
    REQUIRE_FALSE(alive(world, victim));
    const Combatant& c = world.registry().get<Combatant>(ent(soldier));
    CHECK(c.xp == 46);
    CHECK(c.level == 3);
    CHECK(c.hero_name == 0);
    // +10 % of 40 per level.
    CHECK(world.registry().get<Health>(ent(soldier)).max_hp == 52);
    CHECK(world.combat().attack_percent(c, false) == 130);
    CHECK(world.combat().attack_percent(c, true) == 150);

    // Aura: a level-0 ally next to the hero hits 20 % harder (5 -> 6); far away, it does not.
    // Each ally shares a tile with its target: within reach from the first tick.
    const auto near_ally = world.spawn_unit(0, kSoldier, {101, 100});
    const auto far_ally = world.spawn_unit(0, kSoldier, {140, 100});
    const auto dummy_near = world.spawn_unit(1, kVillager, {101, 100});
    const auto dummy_far = world.spawn_unit(1, kVillager, {140, 100});
    // The hero stays still and does not chase, so as not to touch the test targets.
    Command hold = order(CommandType::SetStance, 0, {soldier});
    hold.kind = static_cast<std::uint8_t>(realms::sim::Stance::HoldGround);
    world.issue(hold);
    world.issue(order(CommandType::Attack, 0, {near_ally}, dummy_near));
    world.issue(order(CommandType::Attack, 0, {far_ally}, dummy_far));
    world.step();
    CHECK(hp(world, dummy_near) == 25 - 6);
    CHECK(hp(world, dummy_far) == 25 - 5);
}

TEST_CASE("Combat: with hold position it does not chase; aggressive does") {
    auto chases = [](realms::sim::Stance stance) {
        World world(open_field());
        const auto guard = world.spawn_unit(0, kSoldier, {100, 100});
        world.spawn_unit(1, kVillager, {104, 100});  // 4 tiles away: within sight (6)
        Command st = order(CommandType::SetStance, 0, {guard});
        st.kind = static_cast<std::uint8_t>(stance);
        world.issue(st);
        for (int t = 0; t < 60; ++t) {
            world.step();
        }
        const Position& p = world.registry().get<Position>(ent(guard));
        return p.x.floor_to_int() != 100;
    };
    CHECK(chases(realms::sim::Stance::Aggressive));
    CHECK_FALSE(chases(realms::sim::Stance::HoldGround));
}

TEST_CASE("Combat: attack-move fights on the way and carries on to the destination") {
    World world(open_field());
    std::vector<std::uint32_t> army;
    for (int i = 0; i < 6; ++i) {
        army.push_back(world.spawn_unit(0, kSoldier, {60 + i % 3, 100 + i / 3}));
    }
    std::vector<std::uint32_t> enemies;
    for (int i = 0; i < 3; ++i) {
        enemies.push_back(world.spawn_unit(1, kVillager, {80, 99 + i}));
    }
    Command am = order(CommandType::AttackMove, 0, army);
    am.target = {100, 100};
    world.issue(am);
    for (int t = 0; t < 2400; ++t) {
        world.step();
    }
    for (const auto e : enemies) {
        CHECK_FALSE(alive(world, e));
    }
    std::int32_t near_dest = 0;
    for (const auto e : army) {
        REQUIRE(alive(world, e));
        const Position& p = world.registry().get<Position>(ent(e));
        near_dest += (p.x.floor_to_int() >= 95) ? 1 : 0;
    }
    MESSAGE("units near the destination: " << near_dest << " of 6");
    CHECK(near_dest == 6);
}

TEST_CASE("Combat: a destroyed building frees its tiles and the graph matches a new one") {
    WorldParams p = open_field();
    World world(p);
    const auto house = world.spawn_building(1, realms::test::kHouse, {110, 110}, true);
    REQUIRE(house);
    std::vector<std::uint32_t> army;
    for (int i = 0; i < 8; ++i) {
        army.push_back(world.spawn_unit(0, kSoldier, {105 + i % 4, 106 + i / 4}));
    }
    world.issue(order(CommandType::Attack, 0, army, *house));
    world.step();
    REQUIRE_FALSE(world.movement().grid().passable({110, 110}));
    // 500 health, 2 per blow every 20 ticks and 8 soldiers (those who arrive): < 1000 ticks.
    for (int t = 0; t < 1500 && alive(world, *house); ++t) {
        world.step();
    }
    CHECK_FALSE(alive(world, *house));
    world.step();
    CHECK(world.movement().grid().passable({110, 110}));
    CHECK(world.object_at({111, 111}) == std::nullopt);
    GridSearch search(256, 256);
    CHECK(world.movement().hpa().same_graph(HpaGraph(world.movement().grid(), p.movement.hpa, search)));
}

TEST_CASE("Combat: two equal battles match tick by tick") {
    auto make = []() {
        auto w = std::make_unique<World>(open_field());
        std::vector<std::uint32_t> a;
        std::vector<std::uint32_t> b;
        for (int i = 0; i < 30; ++i) {
            a.push_back(w->spawn_unit(0, i % 3 == 0 ? kArcher : kSoldier, {90 + i % 6, 100 + i / 6}));
            b.push_back(w->spawn_unit(1, i % 3 == 0 ? kArcher : kSoldier, {110 + i % 6, 100 + i / 6}));
        }
        Command ca = order(CommandType::AttackMove, 0, a);
        ca.target = {115, 102};
        Command cb = order(CommandType::AttackMove, 1, b);
        cb.target = {90, 102};
        w->issue(ca);
        w->issue(cb);
        return w;
    };
    auto w1 = make();
    auto w2 = make();
    std::int32_t kills = 0;
    for (int t = 0; t < 600; ++t) {
        w1->step();
        w2->step();
        kills += w1->combat().last_stats().kills;
        REQUIRE(w1->state_hash() == w2->state_hash());
    }
    MESSAGE("casualties in 600 ticks: " << kills);
    CHECK(kills > 10);
}

TEST_CASE("Regression: hash of a 30 against 30 battle after 600 ticks") {
    World world(open_field());
    std::vector<std::uint32_t> a;
    std::vector<std::uint32_t> b;
    for (int i = 0; i < 30; ++i) {
        a.push_back(world.spawn_unit(0, i % 3 == 0 ? kArcher : kSoldier, {90 + i % 6, 100 + i / 6}));
        b.push_back(world.spawn_unit(1, i % 3 == 0 ? kArcher : kSoldier, {110 + i % 6, 100 + i / 6}));
    }
    Command ca = order(CommandType::AttackMove, 0, a);
    ca.target = {115, 102};
    Command cb = order(CommandType::AttackMove, 1, b);
    cb.target = {90, 102};
    world.issue(ca);
    world.issue(cb);
    for (int t = 0; t < 600; ++t) {
        world.step();
    }
    constexpr std::uint64_t kExpectedHash = 0x3b28efa245fb5b83ULL;
    INFO(std::format("hash obtained: 0x{:016x}", world.state_hash()));
    CHECK(world.state_hash() == kExpectedHash);
}

TEST_CASE("Combat: within reach of the target the unit stops, even if it came in attack-move") {
    World world(open_field());
    const auto house = world.spawn_building(1, realms::test::kHouse, {102, 99}, true);
    REQUIRE(house.has_value());
    const auto soldier = world.spawn_unit(0, kSoldier, {100, 100});
    Command c = order(CommandType::AttackMove, 0, {soldier});
    c.target = {140, 100};
    world.issue(c);
    std::int32_t max_x = 0;
    for (int t = 0; t < 400; ++t) {
        world.step();
        max_x = std::max(max_x, world.registry().get<Position>(ent(soldier)).x.floor_to_int());
    }
    // It stays next to the house striking it instead of walking on to its destination.
    CHECK(max_x <= 104);
    // 5 - 3 armour = 2 per blow, one every 20 ticks: about 20 blows in 400 ticks.
    CHECK(world.registry().get<Health>(ent(*house)).hp <= 500 - 2 * 17);
}

TEST_CASE("Combat: an attack-move with no path to its destination ends instead of staying pending") {
    World world(open_field());
    const auto soldier = world.spawn_unit(0, kSoldier, {100, 100});
    // A 2x2-tile pocket closed off by houses: nothing outside is reachable.
    for (const TileCoord o : {TileCoord{98, 98}, TileCoord{100, 98}, TileCoord{102, 98}, TileCoord{98, 100},
                              TileCoord{102, 100}, TileCoord{98, 102}, TileCoord{100, 102}, TileCoord{102, 102}}) {
        REQUIRE(world.spawn_building(1, realms::test::kHouse, o, true).has_value());
    }
    world.step();
    Command c = order(CommandType::AttackMove, 0, {soldier});
    c.target = {200, 200};
    world.issue(c);
    world.step();
    world.step();
    CHECK_FALSE(world.registry().get<Combatant>(ent(soldier)).attack_move);
}

TEST_CASE("Combat: the damage of a blow does not overflow with extreme attacks and levels") {
    realms::sim::CombatStats a;
    a.attack_melee = 1'000'000;
    a.attack_pierce = 1'000'000;
    // 64 levels at +1000 % and aura: more than 650 times the base attack.
    CHECK(realms::sim::hit_damage(a, 65'100, 0, 0, 0) == 1'000'000);
    CHECK(realms::sim::hit_damage(a, 100, 0, 0, 0) == 1'000'000);
    realms::sim::CombatStats weak;
    weak.attack_melee = 1;
    CHECK(realms::sim::hit_damage(weak, 100, 50, 0, 0) == 1);  // the minimum holds
}
