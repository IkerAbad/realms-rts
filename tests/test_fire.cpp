// Fire tests: without siege, attacking a building is setting it on fire; a weak fire
// goes out on its own and a sustained one grows, burns and spreads to neighbouring wood; the
// villagers put it out; stone does not fall to fire: it is left burnt and unusable
// until it is repaired with wood.

#include <cstdint>
#include <vector>

#include <doctest/doctest.h>

#include "sim/fire.hpp"
#include "sim/world.hpp"
#include "test_helpers.hpp"

using realms::sim::Command;
using realms::sim::CommandType;
using realms::sim::Fire;
using realms::sim::Health;
using realms::sim::World;
using realms::sim::WorldParams;
using namespace realms::test;

namespace {

WorldParams flat_two_players() {
    WorldParams p = test_world_params(0, 16);
    p.map.bands = {{realms::sim::kElevationRange, 1}};
    p.demo.player = 1;  // two players
    return p;
}

entt::entity ent(std::uint32_t id) {
    return static_cast<entt::entity>(id);
}

Command order(CommandType type, realms::sim::PlayerId player, std::vector<std::uint32_t> units, std::uint32_t object) {
    Command c;
    c.type = type;
    c.player = player;
    c.units = std::move(units);
    c.object = object;
    return c;
}

std::int32_t hp(const World& w, std::uint32_t id) {
    return w.registry().get<Health>(ent(id)).hp;
}

}  // namespace

TEST_CASE("Fire: a blow without siege takes no health from the building; it sets it on fire") {
    World world(flat_two_players());
    const auto house = *world.spawn_building(1, kHouse, {102, 99}, true);
    const auto soldier = world.spawn_unit(0, kSoldier, {101, 100});
    world.step();
    world.issue(order(CommandType::Attack, 0, {soldier}, house));
    // Up to the first blow and a little after: health does not drop from the blow itself.
    for (int t = 0; t < 5; ++t) {
        world.step();
    }
    CHECK(hp(world, house) == 500);
    CHECK(world.registry().all_of<Fire>(ent(house)));
}

TEST_CASE("Fire: a weak one goes out on its own without damage") {
    WorldParams p = flat_two_players();
    p.unit_types[kSoldier].combat.reload_ticks = 100'000;  // a single blow
    World world(p);
    const auto house = *world.spawn_building(1, kHouse, {102, 99}, true);
    const auto soldier = world.spawn_unit(0, kSoldier, {101, 100});
    world.step();
    world.issue(order(CommandType::Attack, 0, {soldier}, house));
    for (int t = 0; t < 10; ++t) {
        world.step();
    }
    REQUIRE(world.registry().all_of<Fire>(ent(house)));
    CHECK(world.registry().get<Fire>(ent(house)).intensity < 200);
    // 60 intensity below sustain (200) dwindles by 2 per tick: out in 30 ticks.
    for (int t = 0; t < 40; ++t) {
        world.step();
    }
    CHECK_FALSE(world.registry().all_of<Fire>(ent(house)));
    CHECK(hp(world, house) == 500);
}

TEST_CASE("Fire: sustained, a wooden house burns until it falls and sets its neighbour alight") {
    World world(flat_two_players());
    const auto house = *world.spawn_building(1, kHouse, {102, 99}, true);
    const auto neighbor = *world.spawn_building(1, kHouse, {105, 99}, true);  // 1 tile away
    const auto far = *world.spawn_building(1, kHouse, {120, 99}, true);
    std::vector<std::uint32_t> raiders;
    for (std::int32_t i = 0; i < 4; ++i) {
        raiders.push_back(world.spawn_unit(0, kSoldier, {101, 98 + i}));
    }
    world.step();
    world.issue(order(CommandType::Attack, 0, raiders, house));
    // Set alight and abandoned: the attackers leave.
    int t = 0;
    for (; t < 400 && (!world.registry().all_of<Fire>(ent(house)) ||
                       world.registry().get<Fire>(ent(house)).intensity < 300);
         ++t) {
        world.step();
    }
    REQUIRE(t < 400);
    Command away = order(CommandType::Move, 0, raiders, realms::sim::kNoObject);
    away.target = {60, 60};
    world.issue(away);
    int burned_at = -1;
    for (int k = 0; k < 2400 && burned_at < 0; ++k) {
        world.step();
        if (!world.registry().valid(ent(house))) {
            burned_at = k;
        }
    }
    REQUIRE(burned_at >= 0);
    MESSAGE("the house falls " << burned_at / 20 << " s after being left burning on its own");
    CHECK(burned_at < 1200);  // less than a minute
    // The neighbour caught fire; the distant one did not.
    const bool neighbor_hit = !world.registry().valid(ent(neighbor)) ||
                              world.registry().all_of<Fire>(ent(neighbor)) || hp(world, neighbor) < 500;
    CHECK(neighbor_hit);
    CHECK(world.registry().valid(ent(far)));
    CHECK_FALSE(world.registry().all_of<Fire>(ent(far)));
}

TEST_CASE("Fire: the villagers put it out in time") {
    World world(flat_two_players());
    const auto house = *world.spawn_building(1, kHouse, {102, 99}, true);
    std::vector<std::uint32_t> raiders;
    for (std::int32_t i = 0; i < 4; ++i) {
        raiders.push_back(world.spawn_unit(0, kSoldier, {101, 98 + i}));
    }
    std::vector<std::uint32_t> villagers;
    for (std::int32_t i = 0; i < 3; ++i) {
        villagers.push_back(world.spawn_unit(1, kVillager, {110, 98 + i}));
    }
    world.step();
    world.issue(order(CommandType::Attack, 0, raiders, house));
    for (int t = 0; t < 400 && (!world.registry().all_of<Fire>(ent(house)) ||
                                world.registry().get<Fire>(ent(house)).intensity < 300);
         ++t) {
        world.step();
    }
    REQUIRE(world.registry().all_of<Fire>(ent(house)));
    Command away = order(CommandType::Move, 0, raiders, realms::sim::kNoObject);
    away.target = {60, 60};
    world.issue(away);
    world.issue(order(CommandType::Extinguish, 1, villagers, house));
    for (int t = 0; t < 600 && world.registry().all_of<Fire>(ent(house)); ++t) {
        world.step();
    }
    CHECK(world.registry().valid(ent(house)));
    CHECK_FALSE(world.registry().all_of<Fire>(ent(house)));
    CHECK(hp(world, house) > 0);
    // Once finished, nobody carries on with the task of putting it out.
    world.step();
    for (const auto v : villagers) {
        CHECK_FALSE(world.registry().all_of<realms::sim::Extinguisher>(ent(v)));
    }
}

TEST_CASE("Fire: stone is left burnt and unusable and is repaired with wood") {
    WorldParams p = flat_two_players();
    p.building_types[kCenter].material = realms::sim::Material::Stone;
    World world(p);
    const auto center = *world.spawn_building(1, kCenter, {100, 100}, true);
    std::vector<std::uint32_t> raiders;
    for (std::int32_t i = 0; i < 6; ++i) {
        raiders.push_back(world.spawn_unit(0, kSoldier, {97, 98 + i}));
    }
    world.set_stock(1, stock(0, 1000, 0, 0));
    world.step();
    REQUIRE(world.player_state(1).population_cap == 5);
    world.issue(order(CommandType::Attack, 0, raiders, center));
    const auto& reg = world.registry();
    for (int t = 0; t < 6000 && !reg.get<realms::sim::Building>(ent(center)).burned; ++t) {
        world.step();
    }
    REQUIRE(reg.get<realms::sim::Building>(ent(center)).burned);
    // Standing, at 60 % at most, and without function: it gives no room and trains nothing.
    CHECK(reg.valid(ent(center)));
    CHECK(hp(world, center) <= 2000 * 60 / 100);
    CHECK(hp(world, center) > 0);
    world.step();
    CHECK(world.player_state(1).population_cap == 0);
    // The attackers leave it: they can no longer do anything to it.
    for (int t = 0; t < 60; ++t) {
        world.step();
    }
    for (const auto r : raiders) {
        CHECK(reg.get<realms::sim::Combatant>(ent(r)).target == entt::entity{entt::null});
    }
    // With no fire, the villagers repair it paying wood; when done it works again.
    for (int t = 0; t < 600 && reg.all_of<Fire>(ent(center)); ++t) {
        world.step();
    }
    REQUIRE_FALSE(reg.all_of<Fire>(ent(center)));
    std::vector<std::uint32_t> builders;
    for (std::int32_t i = 0; i < 3; ++i) {
        builders.push_back(world.spawn_unit(1, kVillager, {104, 100 + i}));
    }
    world.step();
    world.issue(order(CommandType::Build, 1, builders, center));
    for (int t = 0; t < 3000 && reg.get<realms::sim::Building>(ent(center)).burned; ++t) {
        world.step();
    }
    CHECK_FALSE(reg.get<realms::sim::Building>(ent(center)).burned);
    CHECK(hp(world, center) == 2000);
    const auto wood = world.player_state(1).stock[realms::sim::resource_index(realms::sim::Resource::Wood)];
    // 40 % of the health restored, at 50 % of the wood cost (200): about 40.
    CHECK(wood < 1000);
    CHECK(wood >= 1000 - 45);
    world.step();
    CHECK(world.player_state(1).population_cap == 5);
}

TEST_CASE("Siege: the ram damages buildings (stone too) and ignores units") {
    WorldParams p = flat_two_players();
    p.building_types[kCenter].material = realms::sim::Material::Stone;
    World world(p);
    const auto center = *world.spawn_building(1, kCenter, {100, 100}, true);
    const auto ram = world.spawn_unit(0, kRam, {98, 101});
    const auto enemy = world.spawn_unit(1, kSoldier, {97, 104});  // in sight, but it is a unit
    world.step();
    // An order to attack a unit does not affect it.
    world.issue(order(CommandType::Attack, 0, {ram}, enemy));
    world.step();
    CHECK(world.registry().get<realms::sim::Combatant>(ent(ram)).target != ent(enemy));
    world.issue(order(CommandType::Attack, 0, {ram}, center));
    for (int t = 0; t < 400; ++t) {
        world.step();
    }
    // 50 - 3 armour = 47 per blow every 80 ticks: about 5 blows in 400 ticks.
    CHECK(hp(world, center) <= 2000 - 47 * 4);
    CHECK_FALSE(world.registry().all_of<Fire>(ent(center)));  // damage, not fire
}

TEST_CASE("Requirements: the siege workshop is only placed with finished barracks, and without them it is not charged") {
    World world(flat_two_players());
    const auto villager = world.spawn_unit(0, kVillager, {100, 100});
    world.set_stock(0, stock(0, 1000, 0, 0));
    world.step();
    CHECK_FALSE(world.meets_requirements(0, kWorkshop));
    Command place = order(CommandType::Place, 0, {villager}, realms::sim::kNoObject);
    place.kind = kWorkshop;
    place.target = {110, 110};
    world.issue(place);
    world.step();
    CHECK(world.player_state(0).stock[realms::sim::resource_index(realms::sim::Resource::Wood)] == 1000);
    CHECK_FALSE(world.object_at({111, 111}).has_value());
    // Barracks under construction are not enough; finished, they are.
    REQUIRE(world.spawn_building(0, kBarracks, {120, 100}, false).has_value());
    world.step();
    CHECK_FALSE(world.meets_requirements(0, kWorkshop));
    REQUIRE(world.spawn_building(0, kBarracks, {120, 110}, true).has_value());
    world.step();
    CHECK(world.meets_requirements(0, kWorkshop));
    world.issue(place);
    world.step();
    CHECK(world.player_state(0).stock[realms::sim::resource_index(realms::sim::Resource::Wood)] == 800);
    CHECK(world.object_at({111, 111}).has_value());
}

TEST_CASE("Rubble: a building brought down by siege leaves recoverable materials; burnt, it does not") {
    WorldParams p = flat_two_players();
    p.building_types[kCenter].material = realms::sim::Material::Stone;
    p.building_types[kCenter].cost = stock(0, 200, 100, 0);
    p.building_types[kCenter].hp = 300;
    World world(p);
    const auto center = *world.spawn_building(1, kCenter, {100, 100}, true);
    std::vector<std::uint32_t> rams;
    for (std::int32_t i = 0; i < 2; ++i) {
        rams.push_back(world.spawn_unit(0, kRam, {98, 100 + i}));
    }
    world.step();
    world.issue(order(CommandType::Attack, 0, rams, center));
    for (int t = 0; t < 3000 && world.registry().valid(ent(center)); ++t) {
        world.step();
    }
    REQUIRE_FALSE(world.registry().valid(ent(center)));
    // On the plot, stone rubble: 50 % of 100.
    const auto rubble = world.object_at({101, 101});
    REQUIRE(rubble.has_value());
    const auto& node = world.registry().get<realms::sim::ResourceNode>(ent(*rubble));
    CHECK(node.kind == realms::sim::Resource::Stone);
    CHECK(node.amount == 50);
    CHECK(world.registry().get<realms::sim::Footprint>(ent(*rubble)).size == 3);

    // A wooden house that burns until it falls leaves nothing.
    const auto house = *world.spawn_building(1, kHouse, {120, 100}, true);
    std::vector<std::uint32_t> raiders;
    for (std::int32_t i = 0; i < 4; ++i) {
        raiders.push_back(world.spawn_unit(0, kSoldier, {119, 99 + i}));
    }
    world.step();
    world.issue(order(CommandType::Attack, 0, raiders, house));
    for (int t = 0; t < 3000 && world.registry().valid(ent(house)); ++t) {
        world.step();
    }
    REQUIRE_FALSE(world.registry().valid(ent(house)));
    CHECK_FALSE(world.object_at({120, 100}).has_value());
}

TEST_CASE("Demolition: the villagers dismantle an own building and its materials remain to be gathered") {
    World world(flat_two_players());
    const auto house = *world.spawn_building(0, kHouse, {100, 100}, true);  // wood, it costs 30 wood
    std::vector<std::uint32_t> workers;
    for (std::int32_t i = 0; i < 2; ++i) {
        workers.push_back(world.spawn_unit(0, kVillager, {98, 100 + i}));
    }
    world.step();
    world.issue(order(CommandType::Demolish, 0, workers, house));
    for (int t = 0; t < 2000 && world.registry().valid(ent(house)); ++t) {
        world.step();
    }
    REQUIRE_FALSE(world.registry().valid(ent(house)));
    const auto rubble = world.object_at({100, 100});
    REQUIRE(rubble.has_value());
    const auto& node = world.registry().get<realms::sim::ResourceNode>(ent(*rubble));
    CHECK(node.kind == realms::sim::Resource::Wood);
    CHECK(node.amount == 15);
    // They can be gathered like any node.
    CHECK(realms::sim::EconomySystem::can_gather(world.registry(), ent(*rubble), 0));
}

TEST_CASE("Mining: the sapper ignores the armour of stone; against wood, it sets it on fire") {
    WorldParams p = flat_two_players();
    p.building_types[kCenter].material = realms::sim::Material::Stone;
    p.building_types[kCenter].armor_melee = 40;  // walls no blow goes through
    realms::sim::UnitType sapper = p.unit_types[kSoldier];
    sapper.combat.attack_melee = 9;
    sapper.combat.reload_ticks = 80;
    sapper.combat.undermine = true;
    sapper.combat.buildings_only = true;
    sapper.combat.ignite = 30;
    p.unit_types.push_back(sapper);
    const auto kSapper = static_cast<realms::sim::UnitTypeId>(p.unit_types.size() - 1);
    World world(p);
    const auto center = *world.spawn_building(1, kCenter, {100, 100}, true);
    const auto miner = world.spawn_unit(0, kSapper, {98, 101});
    const auto house = *world.spawn_building(1, kHouse, {110, 100}, true);
    const auto torch = world.spawn_unit(0, kSapper, {109, 100});
    world.step();
    world.issue(order(CommandType::Attack, 0, {miner}, center));
    world.issue(order(CommandType::Attack, 0, {torch}, house));
    for (int t = 0; t < 400; ++t) {
        world.step();
    }
    // 9 per blow without armour, one every 80 ticks: about 5 blows.
    CHECK(hp(world, center) <= 2000 - 9 * 4);
    CHECK_FALSE(world.registry().all_of<Fire>(ent(center)));
    // Against wood it does not mine: its blows only fan a fire, and a single torch
    // does not sustain it (it dwindles more between blows than it adds). Not a scratch.
    CHECK(hp(world, house) == 500);
}
