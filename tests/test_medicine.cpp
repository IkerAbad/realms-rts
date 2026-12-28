// Medicine tests: the wounded unit is admitted to a medical post, is out of action and
// without belongings and heals over time, sooner if there are nurses; beds are
// limited; if the post falls, the admitted die; on discharge (or if taken out) it takes time
// to regroup; patients eat like villagers; outside the posts only light
// wounds heal on their own, when calm.

#include <cstdint>
#include <vector>

#include <doctest/doctest.h>

#include "sim/world.hpp"
#include "test_helpers.hpp"

using realms::sim::Command;
using realms::sim::CommandType;
using realms::sim::Health;
using realms::sim::Patient;
using realms::sim::World;
using realms::sim::WorldParams;
using namespace realms::test;

namespace {

constexpr std::int32_t kReorganize = 50;

struct MedWorld {
    WorldParams params = test_world_params(0, 16);
    realms::sim::BuildingTypeId hospital = 0;
    realms::sim::BuildingTypeId aid = 0;  // aid post: stabilises up to 70 %

    MedWorld() {
        params.map.bands = {{realms::sim::kElevationRange, 1}};
        params.demo.player = 1;
        for (auto& u : params.unit_types) {
            u.treatable = u.combat.buildings_only == false;
        }
        params.unit_types[kVillager].care_skill = 100;  // nurse
        auto& archer = params.unit_types[kArcher].supply;
        archer.rations = 10;
        archer.ration_ticks = 1000;
        archer.ammo = 10;
        archer.ammo_bundle = 5;
        realms::sim::BuildingType h = params.building_types[kHouse];
        h.population = 0;
        h.beds = 2;
        h.nurses = 1;
        h.care_percent = 100;
        h.heal_to_percent = 100;
        hospital = static_cast<realms::sim::BuildingTypeId>(params.building_types.size());
        params.building_types.push_back(h);
        h.heal_to_percent = 70;
        aid = static_cast<realms::sim::BuildingTypeId>(params.building_types.size());
        params.building_types.push_back(h);
        auto& m = params.medicine;
        m.bed_heal_milli_per_tick = 50;
        m.nurse_heal_milli_per_tick = 450;
        m.patients_per_nurse = 1;
        m.patient_ration_ticks = 100;
        m.reorganize_ticks = kReorganize;
        m.care_reach = realms::sim::Fixed::from_ratio(4, 5);
        m.light_wound_percent = 70;
        m.natural_heal_interval_ticks = 10;
        m.calm_ticks = 20;
        params.supply.ration_cost = stock(1, 0, 0, 0);
    }
};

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

void run(World& w, std::int32_t ticks) {
    for (std::int32_t t = 0; t < ticks; ++t) {
        w.step();
    }
}

std::int32_t hp(const World& w, std::uint32_t id) {
    return w.registry().get<Health>(ent(id)).hp;
}

bool admitted(const World& w, std::uint32_t id) {
    const Patient* p = w.registry().try_get<Patient>(ent(id));
    return p != nullptr && p->admitted;
}

// Ticks until the discharge of a soldier with 5 health (of 40), with or without a nurse.
std::int32_t ticks_to_heal(bool nurse) {
    MedWorld mw;
    World world(mw.params);
    world.set_stock(0, stock(1000, 0, 0, 0));
    const auto post = *world.spawn_building(0, mw.hospital, {104, 99}, true);
    const auto soldier = world.spawn_unit(0, kSoldier, {102, 100});
    if (nurse) {
        const auto v = world.spawn_unit(0, kVillager, {106, 98});
        world.issue(order(CommandType::Tend, 0, {v}, post));
    }
    world.set_hp(soldier, 5);
    world.issue(order(CommandType::Treat, 0, {soldier}, post));
    for (std::int32_t t = 0; t < 20'000; ++t) {
        world.step();
        if (world.registry().all_of<realms::sim::Reorganizing>(ent(soldier))) {
            CHECK(hp(world, soldier) == world.registry().get<Health>(ent(soldier)).max_hp);
            return t;
        }
    }
    return -1;
}

}  // namespace

TEST_CASE("Medicine: the wounded unit is admitted without belongings, does not fight and heals; with a nurse, sooner") {
    MedWorld mw;
    World world(mw.params);
    world.set_stock(0, stock(1000, 0, 0, 0));
    const auto post = *world.spawn_building(0, mw.hospital, {104, 99}, true);
    const auto archer = world.spawn_unit(0, kArcher, {100, 100});
    const auto enemy = world.spawn_unit(1, kVillager, {101, 103});  // in its sight
    world.set_hp(archer, 5);
    world.issue(order(CommandType::Treat, 0, {archer}, post));
    run(world, 120);
    REQUIRE(admitted(world, archer));
    const auto& s = world.registry().get<realms::sim::Supply>(ent(archer));
    CHECK(s.ammo == 0);
    CHECK(s.rations == 0);
    CHECK(world.registry().get<realms::sim::Combatant>(ent(archer)).target == entt::entity{entt::null});
    CHECK(hp(world, enemy) == world.registry().get<Health>(ent(enemy)).max_hp);

    const std::int32_t alone = ticks_to_heal(false);
    const std::int32_t attended = ticks_to_heal(true);
    REQUIRE(alone > 0);
    REQUIRE(attended > 0);
    CHECK(attended * 3 < alone);
}

TEST_CASE("Medicine: after discharge it regroups without attacking and then goes back to fighting") {
    MedWorld mw;
    World world(mw.params);
    world.set_stock(0, stock(1000, 0, 0, 0));
    const auto post = *world.spawn_building(0, mw.hospital, {104, 99}, true);
    const auto soldier = world.spawn_unit(0, kSoldier, {102, 100});
    world.set_hp(soldier, 39);
    world.issue(order(CommandType::Treat, 0, {soldier}, post));
    for (std::int32_t t = 0; t < 2000 && !world.registry().all_of<realms::sim::Reorganizing>(ent(soldier)); ++t) {
        world.step();
    }
    REQUIRE(world.registry().all_of<realms::sim::Reorganizing>(ent(soldier)));
    const auto enemy = world.spawn_unit(1, kVillager, {100, 101});
    run(world, kReorganize - 5);
    CHECK(hp(world, enemy) == world.registry().get<Health>(ent(enemy)).max_hp);  // does not attack yet
    run(world, 200);
    CHECK_FALSE(world.registry().all_of<realms::sim::Reorganizing>(ent(soldier)));
    CHECK((!world.registry().valid(ent(enemy)) || hp(world, enemy) < world.registry().get<Health>(ent(enemy)).max_hp));
}

TEST_CASE("Medicine: limited beds; whoever does not fit waits and enters when one is free") {
    MedWorld mw;
    mw.params.building_types[mw.hospital].beds = 1;
    World world(mw.params);
    world.set_stock(0, stock(1000, 0, 0, 0));
    const auto post = *world.spawn_building(0, mw.hospital, {104, 99}, true);
    const auto a = world.spawn_unit(0, kSoldier, {102, 100});
    const auto b = world.spawn_unit(0, kSoldier, {102, 102});
    world.set_hp(a, 30);
    world.set_hp(b, 30);
    world.issue(order(CommandType::Treat, 0, {a, b}, post));
    run(world, 100);
    CHECK(admitted(world, a) != admitted(world, b));
    // Until both have been through the bed and come out.
    for (std::int32_t t = 0;
         t < 5000 && (world.registry().all_of<Patient>(ent(a)) || world.registry().all_of<Patient>(ent(b))); ++t) {
        world.step();
    }
    CHECK(hp(world, a) == world.registry().get<Health>(ent(a)).max_hp);
    CHECK(hp(world, b) == world.registry().get<Health>(ent(b)).max_hp);
}

TEST_CASE("Medicine: if the post falls, the admitted die") {
    MedWorld mw;
    World world(mw.params);
    world.set_stock(0, stock(1000, 0, 0, 0));
    const auto post = *world.spawn_building(0, mw.hospital, {104, 99}, true);
    const auto soldier = world.spawn_unit(0, kSoldier, {102, 100});
    world.set_hp(soldier, 5);
    world.issue(order(CommandType::Treat, 0, {soldier}, post));
    run(world, 60);
    REQUIRE(admitted(world, soldier));
    // It is brought down (here, dismantled by own villagers with the post almost in ruins).
    world.set_hp(post, 1);
    const auto v = world.spawn_unit(0, kVillager, {106, 98});
    world.issue(order(CommandType::Demolish, 0, {v}, post));
    for (std::int32_t t = 0; t < 500 && world.registry().valid(ent(post)); ++t) {
        world.step();
    }
    REQUIRE_FALSE(world.registry().valid(ent(post)));
    run(world, 2);
    CHECK_FALSE(world.registry().valid(ent(soldier)));
}

TEST_CASE("Medicine: another order takes it out of the post, without healing, and it has to regroup") {
    MedWorld mw;
    World world(mw.params);
    world.set_stock(0, stock(1000, 0, 0, 0));
    const auto post = *world.spawn_building(0, mw.hospital, {104, 99}, true);
    const auto soldier = world.spawn_unit(0, kSoldier, {102, 100});
    world.set_hp(soldier, 5);
    world.issue(order(CommandType::Treat, 0, {soldier}, post));
    run(world, 60);
    REQUIRE(admitted(world, soldier));
    Command go = order(CommandType::Move, 0, {soldier}, realms::sim::kNoObject);
    go.target = {90, 100};
    world.issue(go);
    run(world, 2);
    CHECK_FALSE(world.registry().all_of<Patient>(ent(soldier)));
    CHECK(world.registry().all_of<realms::sim::Reorganizing>(ent(soldier)));
    CHECK(hp(world, soldier) < 20);
}

TEST_CASE("Medicine: patients eat from the store; without food they do not improve") {
    MedWorld mw;
    World world(mw.params);
    world.set_stock(0, stock(0, 0, 0, 0));
    const auto post = *world.spawn_building(0, mw.hospital, {104, 99}, true);
    const auto soldier = world.spawn_unit(0, kSoldier, {102, 100});
    world.set_hp(soldier, 5);
    world.issue(order(CommandType::Treat, 0, {soldier}, post));
    run(world, 60);
    REQUIRE(admitted(world, soldier));
    run(world, 400);
    const std::int32_t starving = hp(world, soldier);
    CHECK(starving == 5);  // arrived without belongings and there is no food: it does not improve at all
    world.set_stock(0, stock(10, 0, 0, 0));
    run(world, 400);
    CHECK(hp(world, soldier) > starving);
    CHECK(world.player_state(0).stock[0] < 10);
}

TEST_CASE("Medicine: light wounds heal on their own when calm; serious ones do not; aid stabilises and the rest heals on its own") {
    MedWorld mw;
    World world(mw.params);
    world.set_stock(0, stock(1000, 0, 0, 0));
    const auto light = world.spawn_unit(0, kSoldier, {100, 100});
    const auto serious = world.spawn_unit(0, kSoldier, {100, 104});
    world.set_hp(light, 30);  // 75 %: light
    world.set_hp(serious, 20);  // 50 %: serious
    run(world, 400);
    CHECK(hp(world, light) == 40);
    CHECK(hp(world, serious) == 20);
    // Aid: it raises it to 70 % (28) and, now light, it heals on its own.
    const auto aid = *world.spawn_building(0, mw.aid, {104, 103}, true);
    world.issue(order(CommandType::Treat, 0, {serious}, aid));
    for (std::int32_t t = 0; t < 3000 && !world.registry().all_of<realms::sim::Reorganizing>(ent(serious)); ++t) {
        world.step();
    }
    CHECK(hp(world, serious) == 28);
    run(world, 400);
    CHECK(hp(world, serious) == 40);
}

namespace {

// Ticks until the discharge of a soldier with 5 health tended by the given staff
// (unit types) at a post with a single staff place.
std::int32_t ticks_with_staff(const std::vector<realms::sim::UnitTypeId>& staff_types) {
    MedWorld mw;
    realms::sim::UnitType surgeon = mw.params.unit_types[kVillager];
    surgeon.worker = false;
    surgeon.carry_capacity = 0;
    surgeon.care_skill = 250;
    const auto surgeon_type = static_cast<realms::sim::UnitTypeId>(mw.params.unit_types.size());
    mw.params.unit_types.push_back(surgeon);
    World world(mw.params);
    world.set_stock(0, stock(1000, 0, 0, 0));
    const auto post = *world.spawn_building(0, mw.hospital, {104, 99}, true);
    const auto soldier = world.spawn_unit(0, kSoldier, {102, 100});
    std::vector<std::uint32_t> staff;
    std::int32_t y = 97;
    for (const auto t : staff_types) {
        staff.push_back(world.spawn_unit(0, t == kVillager ? kVillager : surgeon_type, {107, y++}));
    }
    world.issue(order(CommandType::Tend, 0, staff, post));
    run(world, 300);  // the staff are already in place
    world.set_hp(soldier, 5);
    world.issue(order(CommandType::Treat, 0, {soldier}, post));
    for (std::int32_t t = 0; t < 20'000; ++t) {
        world.step();
        if (world.registry().all_of<realms::sim::Reorganizing>(ent(soldier))) {
            return t;
        }
    }
    return -1;
}

}  // namespace

TEST_CASE("Medicine: the surgeon heals sooner than a villager and, with a single place, takes it") {
    constexpr realms::sim::UnitTypeId kSurgeon = 255;  // mark: the test's surgeon
    const std::int32_t nurse = ticks_with_staff({kVillager});
    const std::int32_t surgeon = ticks_with_staff({kSurgeon});
    const std::int32_t both = ticks_with_staff({kVillager, kSurgeon});
    REQUIRE(nurse > 0);
    REQUIRE(surgeon > 0);
    CHECK(surgeon * 3 < nurse * 2);  // skill 250 against 100
    CHECK(both == surgeon);          // the only place belongs to the most skilled
}
