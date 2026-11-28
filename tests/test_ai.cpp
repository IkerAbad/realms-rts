// Tests of the basic AI: it grows its economy, builds barracks and farms, attacks, does not
// cheat (it never spends what it does not have) and is deterministic. Also defeat.

#include <cstdint>
#include <format>
#include <memory>
#include <vector>

#include <doctest/doctest.h>

#include "sim/world.hpp"
#include "test_helpers.hpp"

using realms::sim::Snapshot;
using realms::sim::World;
using realms::sim::WorldParams;
using namespace realms::test;

namespace {

// Two-player match with full setup. Player 1 belongs to the AI; player 0,
// too if both_ai, or else a human who does nothing.
WorldParams ai_game(bool both_ai, std::uint8_t profile = 0) {
    WorldParams p = test_world_params(0, 16);
    p.setup.seed = 21;
    p.setup.starts = {{60, 60}, {196, 196}};
    p.setup.start_search_radius = 60;
    p.setup.min_start_region_tiles = 2000;
    p.setup.start_building = kCenter;
    p.setup.start_unit = kVillager;
    p.setup.start_units = 5;
    p.setup.start_stock = stock(300, 300, 100, 150);
    p.setup.near_start = {{kGoldMine, 1, 6, 10}, {kBerries, 6, 4, 7}, {kTree, 16, 8, 12}};
    p.setup.forest_terrain = 2;
    p.setup.tree_type = kTree;
    p.setup.tree_density_permille = 300;
    p.setup.clear_radius = 7;
    p.ai_players = both_ai ? std::vector<realms::sim::AiSeat>{{0, profile}, {1, profile}}
                           : std::vector<realms::sim::AiSeat>{{1, profile}};
    return p;
}

struct Census {
    std::int32_t workers = 0;
    std::int32_t army = 0;
    std::int32_t barracks = 0;
    std::int32_t farms = 0;
    std::int32_t houses = 0;
};

Census census(const World& world, realms::sim::PlayerId player) {
    Snapshot s;
    world.write_snapshot(s);
    Census c;
    for (const auto& e : s.entities) {
        if (e.owner == player) {
            (e.type == kVillager ? c.workers : c.army) += 1;
        }
    }
    for (const auto& o : s.objects) {
        if (o.kind == realms::sim::ObjectKind::Building && o.owner == player && o.complete) {
            c.barracks += o.type == kBarracks ? 1 : 0;
            c.farms += o.type == kFarm ? 1 : 0;
            c.houses += o.type == kHouse ? 1 : 0;
        }
    }
    return c;
}

}  // namespace

namespace {

// Profile 0: basic; 1: normal. Both with the same rules.
void beats_idle_rival(std::uint8_t profile) {
    INFO("profile " << static_cast<int>(profile));
    World world(ai_game(false, profile));
    std::int32_t waves_seen = 0;
    // 11 minutes: the bases are ~190 tiles apart; the first wave takes a while to arrive.
    for (int t = 0; t < 13200; ++t) {
        world.step();
        const auto& stock = world.player_state(1).stock;
        for (const std::int32_t r : stock) {
            REQUIRE(r >= 0);  // no cheating: never negative
        }
        waves_seen = world.ai().players()[0].waves_sent;
    }
    const Census c = census(world, 1);
    MESSAGE("AI at 11 min: " << c.workers << " villagers, " << c.army << " soldados, " << c.houses << " houses, "
                                 << c.barracks << " cuarteles, " << c.farms << " farms, " << waves_seen << " oleadas");
    CHECK(c.workers >= 12);
    CHECK(c.houses >= 1);
    CHECK(c.barracks >= 1);
    CHECK(waves_seen >= 1);
    // The idle rival does not defend itself: by 11 minutes the AI has defeated it.
    CHECK(world.player_state(0).defeated);
    CHECK_FALSE(world.player_state(1).defeated);
}

}  // namespace

TEST_CASE("Basic AI: against an idle rival it grows, builds barracks, trains and attacks without spending what it does not have") {
    beats_idle_rival(0);
}

TEST_CASE("Normal AI: against an idle rival it grows, builds barracks, trains and attacks without spending what it does not have") {
    beats_idle_rival(1);
}

TEST_CASE("AI: two AIs play the same match tick by tick") {
    auto a = std::make_unique<World>(ai_game(true));
    auto b = std::make_unique<World>(ai_game(true));
    for (int t = 0; t < 1500; ++t) {
        a->step();
        b->step();
        REQUIRE(a->state_hash() == b->state_hash());
    }
}

TEST_CASE("Defeat: no units or buildings after having had them") {
    WorldParams p = test_world_params(0, 16);
    p.map.bands = {{realms::sim::kElevationRange, 1}};
    p.demo.player = 1;  // two players
    World world(p);
    const auto mine = world.spawn_unit(0, kSoldier, {100, 100});
    const auto lone = world.spawn_unit(1, kVillager, {100, 100});
    world.step();
    CHECK(world.player_state(1).started);
    CHECK_FALSE(world.player_state(1).defeated);
    realms::sim::Command attack;
    attack.type = realms::sim::CommandType::Attack;
    attack.player = 0;
    attack.units = {mine};
    attack.object = lone;
    world.issue(attack);
    for (int t = 0; t < 400 && !world.player_state(1).defeated; ++t) {
        world.step();
    }
    CHECK(world.player_state(1).defeated);
    CHECK_FALSE(world.player_state(0).defeated);
}

TEST_CASE("Defeat: when the last finished town centre falls; the rest is removed from the map") {
    WorldParams p = test_world_params(0, 16);
    p.map.bands = {{realms::sim::kElevationRange, 1}};
    p.demo.player = 1;  // two players
    p.building_types[kCenter].hp = 60;  // so it falls soon
    World world(p);
    const auto center = world.spawn_building(1, kCenter, {100, 100}, true);
    REQUIRE(center.has_value());
    // A town centre under construction does not save the player.
    REQUIRE(world.spawn_building(1, kCenter, {120, 100}, false).has_value());
    world.spawn_building(1, kHouse, {100, 110}, true);
    const auto villager = world.spawn_unit(1, kVillager, {110, 110});
    std::vector<std::uint32_t> attackers;
    for (std::int32_t i = 0; i < 6; ++i) {
        attackers.push_back(world.spawn_unit(0, kSoldier, {96, 96 + i}));
    }
    world.step();
    CHECK(world.player_state(1).had_vital);
    realms::sim::Command attack;
    attack.type = realms::sim::CommandType::Attack;
    attack.player = 0;
    attack.units = attackers;
    attack.object = *center;
    world.issue(attack);
    int t = 0;
    for (; t < 2000 && !world.player_state(1).defeated; ++t) {
        world.step();
    }
    REQUIRE(world.player_state(1).defeated);
    CHECK_FALSE(world.player_state(0).defeated);
    world.step();  // removal happens at the start of the next economy tick
    // Neither the house, nor the town centre under construction, nor the villager remain on the map.
    Snapshot s;
    world.write_snapshot(s);
    for (const auto& e : s.entities) {
        CHECK(e.owner != 1);
        CHECK(e.id != villager);
    }
    for (const auto& o : s.objects) {
        CHECK_FALSE((o.kind == realms::sim::ObjectKind::Building && o.owner == 1));
    }
    // Defeat is final.
    for (int k = 0; k < 40; ++k) {
        world.step();
    }
    CHECK(world.player_state(1).defeated);
}

TEST_CASE("Regression: hash of an AI against AI match of 3000 ticks") {
    World world(ai_game(true));
    for (int t = 0; t < 3000; ++t) {
        world.step();
    }
    constexpr std::uint64_t kExpectedHash = 0xd900968030ae71a8ULL;
    INFO(std::format("hash obtained: 0x{:016x}", world.state_hash()));
    CHECK(world.state_hash() == kExpectedHash);
}

TEST_CASE("Regression: hash of a normal AI against normal AI match of 3000 ticks") {
    World world(ai_game(true, 1));
    for (int t = 0; t < 3000; ++t) {
        world.step();
    }
    constexpr std::uint64_t kExpectedHash = 0x5c0439085f51ec9dULL;
    INFO(std::format("hash obtained: 0x{:016x}", world.state_hash()));
    CHECK(world.state_hash() == kExpectedHash);
}
