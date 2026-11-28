// Disease in camp (H3): a crowded, stopped camp falls sick; a small wave or
// an army on the march does not; the sick infect others; a medical post nearby slows it and,
// admitted, a unit heals sooner and without losing health; while sick a unit hits, marches and lives
// worse; and without crowded camps, nothing changes (not even the hash).

#include <algorithm>
#include <cstdint>
#include <vector>

#include <doctest/doctest.h>

#include "sim/disease.hpp"
#include "sim/world.hpp"
#include "test_helpers.hpp"

using realms::sim::Command;
using realms::sim::CommandType;
using realms::sim::DiseaseParams;
using realms::sim::Health;
using realms::sim::Sickness;
using realms::sim::World;
using realms::sim::WorldParams;
using namespace realms::test;

namespace {

constexpr std::int32_t kIllness = 2400;
constexpr std::int32_t kSickAfter = 3600;

// The figures of data/config/engine.toml.
DiseaseParams disease() {
    DiseaseParams d;
    d.enabled = true;
    d.check_every_ticks = 20;
    d.cell_tiles = 3;
    d.crowd_troops = 20;
    d.sick_after_ticks = kSickAfter;
    d.sick_spread_percent = 50;
    d.contagion_percent = 50;
    d.contagion_max_sick = 4;
    d.care_radius_tiles = 8;
    d.care_exposure_percent = 25;
    d.illness_ticks = kIllness;
    d.sick_hp_interval_ticks = 100;
    d.ward_recovery_percent = 200;
    return d;
}

WorldParams world_params(bool enabled = true) {
    WorldParams p = test_world_params(0, 16);
    p.map.bands = {{realms::sim::kElevationRange, 1}};
    p.disease = disease();
    p.disease.enabled = enabled;
    p.combat.sick_attack_percent = 70;
    p.movement.sick_speed_percent = 75;
    for (auto& u : p.unit_types) {
        u.morale_resolve = u.worker ? 0 : 50;  // troops have morale; villagers do not
    }
    return p;
}

entt::entity ent(std::uint32_t id) {
    return static_cast<entt::entity>(id);
}

Command order(CommandType type, std::vector<std::uint32_t> units, realms::sim::TileCoord target = {},
              std::uint32_t object = realms::sim::kNoObject) {
    Command c;
    c.type = type;
    c.player = 0;
    c.units = std::move(units);
    c.target = target;
    c.object = object;
    return c;
}

// n soldiers in rows of 6 from (x0, y0), ordered to gather at `camp`.
std::vector<std::uint32_t> camp(World& w, std::int32_t n, realms::sim::TileCoord camp_at) {
    std::vector<std::uint32_t> ids;
    for (std::int32_t i = 0; i < n; ++i) {
        ids.push_back(w.spawn_unit(0, kSoldier, {camp_at.x - 10 + i % 6, camp_at.y - 10 + i / 6}));
    }
    w.issue(order(CommandType::Move, ids, camp_at));
    return ids;
}

// Advances `ticks` and returns how many fell sick in that time.
std::int32_t fell_sick(World& w, std::int32_t ticks) {
    std::int32_t n = 0;
    for (std::int32_t t = 0; t < ticks; ++t) {
        w.step();
        n += w.disease().last_stats().fell_sick;
    }
    return n;
}

std::int32_t exposed_now(const World& w) {
    return static_cast<std::int32_t>(w.registry().view<const Sickness>().size());
}

void make_sick(World& w, std::uint32_t id) {
    w.registry_for_setup().emplace_or_replace<Sickness>(ent(id), Sickness{0, kIllness, 0});
}

}  // namespace

TEST_CASE("Disease: a stopped camp of 30 falls sick, and not before 3 minutes") {
    World world(world_params());
    camp(world, 30, {100, 100});
    CHECK(fell_sick(world, kSickAfter) == 0);  // nobody before the lowest threshold
    CHECK(exposed_now(world) == 30);           // but they are all being exposed
    const std::int32_t later = fell_sick(world, 3000);
    MESSAGE("enfermaron ", later, " out of 30 between minute 3 and 5.5");
    CHECK(later >= 15);
}

TEST_CASE("Disease: neither a stopped wave of 12 nor 30 on the march are exposed") {
    SUBCASE("12 stopped") {
        World world(world_params());
        camp(world, 12, {100, 100});
        CHECK(fell_sick(world, 6000) == 0);
        CHECK(exposed_now(world) == 0);
    }
    SUBCASE("30 going back and forth") {
        World world(world_params());
        const auto army = camp(world, 30, {100, 100});
        std::int32_t fell = 0;
        for (int leg = 0; leg < 15; ++leg) {
            world.issue(order(CommandType::Move, army, leg % 2 == 0 ? realms::sim::TileCoord{130, 100}
                                                                    : realms::sim::TileCoord{100, 100}));
            fell += fell_sick(world, 400);
        }
        CHECK(fell == 0);
    }
}

TEST_CASE("Disease: each unit has its threshold, between 3 and 4.5 minutes") {
    World world(world_params());
    std::vector<std::int32_t> thresholds;
    for (std::uint32_t i = 1; i <= 50; ++i) {
        const std::int32_t t = world.disease().threshold(ent(i));
        CHECK(t >= kSickAfter);
        CHECK(t <= kSickAfter * 3 / 2);
        thresholds.push_back(t);
    }
    std::ranges::sort(thresholds);
    CHECK(std::ranges::unique(thresholds).size() < 50);  // few repeat: there is a spread
    CHECK(thresholds.front() < thresholds.back());
}

TEST_CASE("Disease: the sick infect those around them") {
    const auto sick_by = [](bool seeded) {
        World world(world_params());
        const auto army = camp(world, 30, {100, 100});
        if (seeded) {
            for (std::size_t i = 0; i < 4; ++i) {
                make_sick(world, army[i]);
            }
        }
        return fell_sick(world, 2500);
    };
    CHECK(sick_by(false) == 0);  // still below the threshold
    const std::int32_t seeded = sick_by(true);
    MESSAGE("with 4 sick in the camp, there fell sick ", seeded, " more in 2 minutes");
    CHECK(seeded >= 10);  // 4 sick: they are exposed three times as fast and pass the threshold sooner
}

TEST_CASE("Disease: a medical post nearby leaves the exposure at a quarter") {
    WorldParams p = world_params();
    p.building_types[kHouse].beds = 2;  // the house acts as a medical post
    World world(p);
    REQUIRE(world.spawn_building(0, kHouse, {104, 96}, true).has_value());
    const auto army = camp(world, 30, {100, 100});
    CHECK(fell_sick(world, 6000) == 0);  // at 25 %, it would take more than 12 minutes
    const auto& sk = world.registry().get<Sickness>(ent(army.front()));
    CHECK(sk.exposure > 0);
    CHECK(sk.exposure < kSickAfter / 2);
}

TEST_CASE("Disease: a sick unit hits at 70 %, marches at 75 % and loses health; then it heals") {
    // Each in its own world, along the same path: the terrain does not change the count.
    const auto marched = [](bool ill) {
        World world(world_params());
        const auto id = world.spawn_unit(0, kSoldier, {100, 100});
        if (ill) {
            make_sick(world, id);
        }
        world.issue(order(CommandType::Move, {id}, {140, 100}));
        for (int t = 0; t < 100; ++t) {
            world.step();
        }
        return world.registry().get<realms::sim::Position>(ent(id)).x.raw() - realms::sim::Fixed::from_int(100).raw();
    };
    const std::int64_t fast = marched(false);
    const std::int64_t slow = marched(true);
    REQUIRE(fast > 0);
    CHECK(slow * 100 >= fast * 73);
    CHECK(slow * 100 <= fast * 77);

    World world(world_params());
    const auto sick = world.spawn_unit(0, kSoldier, {100, 100});
    const auto well = world.spawn_unit(0, kSoldier, {100, 104});
    make_sick(world, sick);
    const auto& reg = world.registry();
    const std::int32_t healthy =
        world.combat().attack_percent(reg, ent(well), reg.get<realms::sim::Combatant>(ent(well)), false);
    CHECK(world.combat().attack_percent(reg, ent(sick), reg.get<realms::sim::Combatant>(ent(sick)), false) ==
          healthy * 70 / 100);

    const std::int32_t hp0 = reg.get<Health>(ent(sick)).hp;
    for (int t = 0; t < 100; ++t) {
        world.step();
    }
    realms::sim::Snapshot s;
    world.write_snapshot(s);
    const auto flag = [&](std::uint32_t id) {
        return std::ranges::find(s.entities, id, &realms::sim::SnapshotEntity::id)->sick;
    };
    CHECK(flag(sick));
    CHECK_FALSE(flag(well));
    CHECK(reg.get<Health>(ent(sick)).hp == hp0 - 1);  // 1 health every 100 ticks

    for (int t = 100; t < kIllness; ++t) {
        world.step();
    }
    CHECK_FALSE(reg.get<Sickness>(ent(sick)).sick());  // heals after 2 minutes
    CHECK(reg.get<Health>(ent(sick)).hp == hp0 - kIllness / 100);  // also the last tick
    for (int t = 0; t < 40; ++t) {
        world.step();  // no crowded camp and with exposure at 0: the component goes away
    }
    CHECK_FALSE(reg.all_of<Sickness>(ent(sick)));
}

TEST_CASE("Disease: admitted to a medical post it loses no health and heals twice as fast") {
    WorldParams p = world_params();
    for (auto& u : p.unit_types) {
        u.treatable = !u.combat.buildings_only;
    }
    p.building_types[kHouse].beds = 2;
    p.building_types[kHouse].care_percent = 100;
    p.building_types[kHouse].heal_to_percent = 100;
    p.medicine.bed_heal_milli_per_tick = 1;  // barely heals wounds: stays admitted
    p.medicine.patient_ration_ticks = 100;
    p.medicine.care_reach = realms::sim::Fixed::from_ratio(4, 5);
    p.supply.ration_cost = stock(1, 0, 0, 0);
    World world(p);
    world.set_stock(0, stock(1000, 0, 0, 0));
    const auto post = *world.spawn_building(0, kHouse, {104, 99}, true);
    const auto soldier = world.spawn_unit(0, kSoldier, {102, 100});
    world.set_hp(soldier, 20);
    world.issue(order(CommandType::Treat, {soldier}, {}, post));
    for (int t = 0; t < 200; ++t) {
        world.step();
    }
    const realms::sim::Patient* pt = world.registry().try_get<realms::sim::Patient>(ent(soldier));
    REQUIRE((pt != nullptr && pt->admitted));
    make_sick(world, soldier);
    const std::int32_t hp0 = world.registry().get<Health>(ent(soldier)).hp;
    for (int t = 0; t < kIllness / 2 + 10; ++t) {
        world.step();
    }
    const Sickness* sk = world.registry().try_get<Sickness>(ent(soldier));
    CHECK((sk == nullptr || !sk->sick()));  // heals (and, with no exposure, no component)
    CHECK(world.registry().get<Health>(ent(soldier)).hp >= hp0);
}

TEST_CASE("Disease: without crowded camps nothing changes, not even the hash") {
    const auto play = [](bool enabled) {
        World world(world_params(enabled));
        for (int i = 0; i < 8; ++i) {
            const auto id = world.spawn_unit(0, kSoldier, {80 + i * 5, 100});
            world.issue(order(CommandType::Move, {id}, {80 + i * 5, 130}));
        }
        for (int t = 0; t < 3000; ++t) {
            world.step();
        }
        CHECK(world.registry().view<const Sickness>().empty());
        return world.state_hash();
    };
    CHECK(play(true) == play(false));
}

