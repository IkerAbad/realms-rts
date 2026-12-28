// Supply tests (M6): rations are used up over time; without them
// attack drops, villagers work more slowly and troops end up starving
// to death; next to an own building that supplies, provisions and ammunition are replenished
// paying from the store; a ranged unit without ammunition does not shoot.

#include <cstdint>
#include <vector>

#include <doctest/doctest.h>

#include "sim/supply.hpp"
#include "sim/world.hpp"
#include "test_helpers.hpp"

using realms::sim::Combatant;
using realms::sim::Command;
using realms::sim::CommandType;
using realms::sim::Health;
using realms::sim::Stock;
using realms::sim::Supply;
using realms::sim::World;
using realms::sim::WorldParams;
using namespace realms::test;

namespace {

constexpr std::int32_t kRations = 3;
constexpr std::int32_t kRationTicks = 10;
constexpr std::int32_t kStarveAfter = 40;
constexpr std::int32_t kStarveEvery = 5;
constexpr std::int32_t kAmmo = 4;
constexpr std::int32_t kBundle = 2;

WorldParams supplied_world() {
    WorldParams p = test_world_params(0, 16);
    p.map.bands = {{realms::sim::kElevationRange, 1}};
    p.demo.player = 1;  // two players
    for (auto& u : p.unit_types) {
        u.supply.rations = kRations;
        u.supply.ration_ticks = kRationTicks;
        u.supply.starves = !u.worker;
    }
    auto& archer = p.unit_types[kArcher].supply;
    archer.ammo = kAmmo;
    archer.ammo_bundle = kBundle;
    archer.ammo_cost = stock(0, 1, 0, 0);
    p.building_types[kCenter].supplies = true;
    p.supply.resupply_radius_tiles = 3;
    p.supply.resupply_interval_ticks = 1;
    p.supply.ration_cost = stock(1, 0, 0, 0);
    p.supply.starve_after_ticks = kStarveAfter;
    p.supply.starve_hp_interval_ticks = kStarveEvery;
    p.combat.hungry_attack_percent = 60;
    p.economy.hungry_work_percent = 50;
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

const Supply& supply_of(const World& w, std::uint32_t id) {
    return w.registry().get<Supply>(ent(id));
}

void run(World& w, std::int32_t ticks) {
    for (std::int32_t t = 0; t < ticks; ++t) {
        w.step();
    }
}

}  // namespace

TEST_CASE("Supply: works_this_tick spreads the work evenly") {
    for (const std::int32_t percent : {0, 25, 50, 73, 100}) {
        std::int32_t worked = 0;
        for (realms::sim::Tick t = 0; t < 1000; ++t) {
            worked += realms::sim::works_this_tick(t, percent) ? 1 : 0;
        }
        CHECK(worked == percent * 10);
    }
    // With 50 %, one yes and one no.
    CHECK(realms::sim::works_this_tick(0, 50) != realms::sim::works_this_tick(1, 50));
}

TEST_CASE("Supply: rations are used up and with hunger the attack drops") {
    World world(supplied_world());
    const auto soldier = world.spawn_unit(0, kSoldier, {100, 100});
    world.step();
    CHECK(supply_of(world, soldier).rations == kRations);
    const auto& c = world.registry().get<Combatant>(ent(soldier));
    const std::int32_t fed = world.combat().attack_percent(world.registry(), ent(soldier), c, false);
    run(world, kRations * kRationTicks);
    CHECK(supply_of(world, soldier).hungry());
    const std::int32_t hungry = world.combat().attack_percent(world.registry(), ent(soldier), c, false);
    CHECK(hungry == fed * 60 / 100);
}

TEST_CASE("Supply: prolonged hunger kills the troops; the villagers, no") {
    World world(supplied_world());
    const auto soldier = world.spawn_unit(0, kSoldier, {100, 100});
    const auto villager = world.spawn_unit(0, kVillager, {104, 100});
    const std::int32_t full = world.registry().get<Health>(ent(soldier)).hp;
    run(world, kRations * kRationTicks + kStarveAfter);
    CHECK(world.registry().get<Health>(ent(soldier)).hp == full);  // still holding out
    run(world, kStarveEvery * 3);
    CHECK(world.registry().get<Health>(ent(soldier)).hp == full - 3);
    run(world, kStarveEvery * full);
    CHECK_FALSE(world.registry().valid(ent(soldier)));
    CHECK(world.supply().last_stats().starved == 0);  // died before; this tick, nobody
    REQUIRE(world.registry().valid(ent(villager)));
    CHECK(world.registry().get<Health>(ent(villager)).hp == world.registry().get<Health>(ent(villager)).max_hp);
}

TEST_CASE("Supply: next to an own building that supplies, provisions are replenished paying food") {
    World world(supplied_world());
    world.set_stock(0, stock(100, 0, 0, 0));
    REQUIRE(world.spawn_building(0, kCenter, {104, 99}, true));
    const auto near = world.spawn_unit(0, kSoldier, {102, 100});
    const auto far = world.spawn_unit(0, kSoldier, {90, 100});
    run(world, kRations * kRationTicks * 4);
    CHECK_FALSE(supply_of(world, near).hungry());
    CHECK(supply_of(world, far).hungry());
    // Food used up = rations replenished.
    CHECK(world.player_state(0).stock[0] < 100);
    CHECK(world.player_state(0).stock[0] >= 100 - 4 * kRations);
}

TEST_CASE("Supply: without food in the store there are no rations; the enemy building does not supply") {
    World world(supplied_world());
    world.set_stock(0, stock(0, 0, 0, 0));
    world.set_stock(1, stock(100, 0, 0, 0));
    REQUIRE(world.spawn_building(0, kCenter, {104, 99}, true));
    REQUIRE(world.spawn_building(1, kCenter, {104, 109}, true));
    const auto broke = world.spawn_unit(0, kSoldier, {102, 100});
    const auto foreign = world.spawn_unit(0, kSoldier, {102, 110});
    world.issue(order(CommandType::SetStance, 0, {broke, foreign}, realms::sim::kNoObject));
    run(world, kRations * kRationTicks + 1);
    CHECK(supply_of(world, broke).hungry());
    CHECK(supply_of(world, foreign).hungry());
    CHECK(world.player_state(1).stock[0] == 100);
}

TEST_CASE("Supply: the ranged unit uses ammunition, without it does not shoot and replenishes it paying wood") {
    World world(supplied_world());
    world.set_stock(0, stock(1000, 0, 0, 0));
    REQUIRE(world.spawn_building(0, kCenter, {94, 99}, true));
    const auto archer = world.spawn_unit(0, kArcher, {98, 100});
    const auto dummy = world.spawn_unit(1, kVillager, {101, 100});
    world.issue(order(CommandType::Attack, 0, {archer}, dummy));
    run(world, 400);
    CHECK(supply_of(world, archer).ammo == 0);
    const std::int32_t after_volley = world.registry().get<Health>(ent(dummy)).hp;
    CHECK(after_volley < world.registry().get<Health>(ent(dummy)).max_hp);
    run(world, 200);
    CHECK(world.registry().get<Health>(ent(dummy)).hp == after_volley);  // it no longer shoots
    // With wood, next to the centre, it replenishes kBundle at a time.
    world.set_stock(0, stock(1000, 1, 0, 0));
    run(world, 2);
    CHECK(supply_of(world, archer).ammo == kBundle);
    CHECK(world.player_state(0).stock[1] == 0);
}

TEST_CASE("Supply: a hungry villager gathers at half the rate") {
    const auto gathered = [](bool hungry) {
        WorldParams p = supplied_world();
        auto& v = p.unit_types[kVillager];
        v.carry_capacity = 1000;  // it is not going to unload: only the rate is measured
        if (hungry) {
            v.supply.rations = 1;
            v.supply.ration_ticks = 1;
        } else {
            v.supply.rations = 1000;
            v.supply.ration_ticks = 1000;
        }
        World world(p);
        const auto node = *world.spawn_node(kGoldMine, {102, 100});
        const auto villager = world.spawn_unit(0, kVillager, {100, 100});
        world.issue(order(CommandType::Gather, 0, {villager}, node));
        run(world, 1000);
        realms::sim::Snapshot snap;
        world.write_snapshot(snap);
        return snap.entities.front().carried;
    };
    const std::int32_t fed = gathered(false);
    const std::int32_t hungry = gathered(true);
    CHECK(fed > 20);
    CHECK(hungry * 2 >= fed - 2);
    CHECK(hungry * 2 <= fed + 2);
}

namespace {

constexpr realms::sim::UnitTypeId kMule = 4;  // after the types of test_unit_types()
constexpr std::int32_t kMuleLoad = 20;
constexpr std::int32_t kCampStore = 100;

// With a baggage train (pack mule) and a field camp.
struct ConvoyWorld {
    WorldParams params = supplied_world();
    realms::sim::BuildingTypeId camp = 0;

    ConvoyWorld() {
        realms::sim::UnitType mule = params.unit_types[kVillager];
        mule.worker = false;
        mule.carry_capacity = 0;
        mule.convoy_capacity = kMuleLoad;
        mule.speed = realms::sim::Fixed::from_ratio(1, 5);
        mule.supply.rations = 0;  // no hunger of its own unless the test asks for it
        params.unit_types.push_back(mule);
        realms::sim::BuildingType c = params.building_types[kHouse];
        c.population = 0;
        c.supplies = true;
        c.store_capacity = kCampStore;
        c.store_target = stock(60, 30, 0, 0, 10);
        c.hp = 60;  // dismantled quickly in the lost-camp test
        camp = static_cast<realms::sim::BuildingTypeId>(params.building_types.size());
        params.building_types.push_back(c);
        params.supply.convoy_mix = stock(50, 30, 0, 0, 20);
        params.supply.load_ticks = 5;
        params.supply.convoy_reach = realms::sim::Fixed::from_ratio(4, 5);
    }
};

const realms::sim::Carrier& carrier_of(const World& w, std::uint32_t id) {
    return w.registry().get<realms::sim::Carrier>(ent(id));
}

}  // namespace

TEST_CASE("Convoy: the baggage train loads at home according to the split, paying from the store, and stays") {
    ConvoyWorld cw;
    World world(cw.params);
    world.set_stock(0, stock(1000, 1000, 0, 0, 1000));
    const auto center = *world.spawn_building(0, kCenter, {104, 99}, true);
    const auto mule = world.spawn_unit(0, kMule, {95, 100});
    world.step();
    world.issue(order(CommandType::Convoy, 0, {mule}, center));
    run(world, 400);
    const auto& c = carrier_of(world, mule);
    CHECK(c.load == stock(10, 6, 0, 0, 4));  // 50 % · 30 % · 20 % of 20
    CHECK(c.task == realms::sim::ConvoyTask::Idle);
    CHECK(world.player_state(0).stock == stock(990, 994, 0, 0, 996));
}

TEST_CASE("Convoy: the route fills the camp, which supplies without touching the player's store") {
    ConvoyWorld cw;
    World world(cw.params);
    world.set_stock(0, stock(1000, 1000, 0, 0, 1000));
    REQUIRE(world.spawn_building(0, kCenter, {104, 99}, true));
    const auto camp = *world.spawn_building(0, cw.camp, {80, 100}, true);
    const auto mule = world.spawn_unit(0, kMule, {100, 100});
    world.step();
    world.issue(order(CommandType::Convoy, 0, {mule}, camp));
    run(world, 1500);
    const auto& store = world.registry().get<realms::sim::SupplyStore>(ent(camp)).stock;
    CHECK(store[0] >= 20);  // at least two food trips
    // A hungry soldier next to the camp eats from its store.
    const Stock before = world.player_state(0).stock;
    const std::int32_t store_food = store[0];
    const auto soldier = world.spawn_unit(0, kSoldier, {79, 103});
    world.issue(order(CommandType::Stop, 0, {mule}, realms::sim::kNoObject));  // so that it does not bring more
    run(world, 3);
    CHECK(supply_of(world, soldier).rations == kRations);  // born full: it uses nothing
    run(world, kRationTicks * 2 + 1);                       // uses two and replenishes them
    CHECK(supply_of(world, soldier).rations >= kRations - 1);
    CHECK(world.registry().get<realms::sim::SupplyStore>(ent(camp)).stock[0] < store_food);
    CHECK(world.player_state(0).stock == before);
}

TEST_CASE("Convoy: a loaded and stopped baggage train supplies the troops around it with its load") {
    ConvoyWorld cw;
    cw.params.unit_types[kMule].supply.rations = 2;  // its animals eat from the load
    cw.params.unit_types[kMule].supply.ration_ticks = 100;
    World world(cw.params);
    world.set_stock(0, stock(1000, 1000, 0, 0, 1000));
    const auto center = *world.spawn_building(0, kCenter, {104, 99}, true);
    const auto mule = world.spawn_unit(0, kMule, {100, 100});
    world.step();
    world.issue(order(CommandType::Convoy, 0, {mule}, center));
    run(world, 200);
    REQUIRE(carrier_of(world, mule).load[0] == 10);
    // Far from any building.
    Command go = order(CommandType::Move, 0, {mule}, realms::sim::kNoObject);
    go.target = {60, 100};
    world.issue(go);
    run(world, 400);
    const std::int32_t food = carrier_of(world, mule).load[0];
    CHECK(food < 10);  // its animals ate from the load
    CHECK_FALSE(supply_of(world, mule).hungry());
    const auto soldier = world.spawn_unit(0, kSoldier, {59, 101});
    run(world, kRationTicks * kRations * 2);  // without resupplying, it would already be hungry
    CHECK_FALSE(supply_of(world, soldier).hungry());
    CHECK(carrier_of(world, mule).load[0] < food);
}

TEST_CASE("Convoy: another order leaves the route and keeps the load; once the camp is lost, it stops") {
    ConvoyWorld cw;
    World world(cw.params);
    world.set_stock(0, stock(1000, 1000, 0, 0, 1000));
    REQUIRE(world.spawn_building(0, kCenter, {104, 99}, true));
    const auto camp = *world.spawn_building(0, cw.camp, {60, 100}, true);
    const auto mule = world.spawn_unit(0, kMule, {100, 100});
    world.step();
    world.issue(order(CommandType::Convoy, 0, {mule}, camp));
    run(world, 60);  // loaded (what the camp lacks: food first) and on the way
    REQUIRE(carrier_of(world, mule).task == realms::sim::ConvoyTask::Unload);
    const Stock load = carrier_of(world, mule).load;
    CHECK(load[0] == kMuleLoad);
    world.issue(order(CommandType::Stop, 0, {mule}, realms::sim::kNoObject));
    run(world, 2);
    CHECK(carrier_of(world, mule).task == realms::sim::ConvoyTask::Idle);
    CHECK(carrier_of(world, mule).load == load);

    world.issue(order(CommandType::Convoy, 0, {mule}, camp));
    run(world, 2);
    REQUIRE(carrier_of(world, mule).task == realms::sim::ConvoyTask::Unload);
    // Some villagers dismantle the camp before it arrives.
    const auto v1 = world.spawn_unit(0, kVillager, {59, 99});
    const auto v2 = world.spawn_unit(0, kVillager, {62, 99});
    world.issue(order(CommandType::Demolish, 0, {v1, v2}, camp));
    for (std::int32_t t = 0; t < 2000 && world.registry().valid(ent(camp)); ++t) {
        world.step();
    }
    REQUIRE_FALSE(world.registry().valid(ent(camp)));
    run(world, 2);
    CHECK(carrier_of(world, mule).task == realms::sim::ConvoyTask::Idle);
    CHECK(carrier_of(world, mule).load == load);
}

TEST_CASE("Trebuchet: it is assembled at the camp with what the convoy brought, does not move and brings down from afar") {
    ConvoyWorld cw;
    // Test trebuchet: the ram, immobile and with long reach.
    realms::sim::UnitType treb = cw.params.unit_types[kRam];
    treb.speed = realms::sim::Fixed{};
    treb.cost = stock(0, 50, 0, 0, 10);
    treb.train_ticks = 10;
    treb.combat.range = realms::sim::Fixed::from_int(8);
    treb.combat.sight_tiles = 8;
    treb.combat.projectile_speed = realms::sim::Fixed::from_ratio(1, 4);
    treb.supply = {};
    const auto treb_type = static_cast<realms::sim::UnitTypeId>(cw.params.unit_types.size());
    cw.params.unit_types.push_back(treb);
    auto& camp_type = cw.params.building_types[cw.camp];
    camp_type.trains = {treb_type};
    camp_type.store_target = stock(20, 50, 0, 0, 10);
    World world(cw.params);
    world.set_stock(0, stock(1000, 1000, 0, 0, 1000));
    REQUIRE(world.spawn_building(0, kCenter, {104, 99}, true));
    const auto camp = *world.spawn_building(0, cw.camp, {80, 100}, true);
    const auto enemy = *world.spawn_building(1, kHouse, {72, 101}, true);
    std::vector<std::uint32_t> mules;
    for (std::int32_t i = 0; i < 3; ++i) {
        mules.push_back(world.spawn_unit(0, kMule, {100, 100 + i}));
    }
    world.step();
    world.issue(order(CommandType::Convoy, 0, mules, camp));
    // The convoys carry what the camp lacks: wood and iron included.
    for (std::int32_t t = 0; t < 4000; ++t) {
        world.step();
        const auto& store = world.registry().get<realms::sim::SupplyStore>(ent(camp)).stock;
        if (store[1] >= 50 && store[4] >= 10) {
            break;
        }
    }
    const auto& store = world.registry().get<realms::sim::SupplyStore>(ent(camp)).stock;
    REQUIRE(store[1] >= 50);
    REQUIRE(store[4] >= 10);
    world.issue(order(CommandType::Stop, 0, mules, realms::sim::kNoObject));
    const Stock player_before = world.player_state(0).stock;
    Command train = order(CommandType::Train, 0, {}, camp);
    train.kind = treb_type;
    world.issue(train);
    run(world, 30);
    CHECK(world.player_state(0).stock == player_before);  // the camp paid for it
    realms::sim::Snapshot snap;
    world.write_snapshot(snap);
    const auto it = std::ranges::find(snap.entities, treb_type, &realms::sim::SnapshotEntity::type);
    REQUIRE(it != snap.entities.end());
    const auto treb_id = it->id;
    const auto where = it->pos;
    // It does not move.
    Command go = order(CommandType::Move, 0, {treb_id}, realms::sim::kNoObject);
    go.target = {120, 120};
    world.issue(go);
    run(world, 100);
    const auto& pos = world.registry().get<realms::sim::Position>(ent(treb_id));
    CHECK(pos.x == where.x);
    CHECK(pos.y == where.y);
    // It brings down the enemy house from afar (about 7 tiles away).
    const std::int32_t full = world.registry().get<Health>(ent(enemy)).hp;
    run(world, 600);
    CHECK((!world.registry().valid(ent(enemy)) || world.registry().get<Health>(ent(enemy)).hp < full));
}

// --- Foraging and plunder (C2) --------------------------------------------------------

namespace {

WorldParams foraging_world() {
    WorldParams p = supplied_world();
    p.supply.forage = true;
    p.supply.forage_reach_tiles = 2;
    p.supply.forest_forage_ticks = 50;
    p.supply.starve_after_ticks = 100000;  // so that it does not die while we watch
    return p;
}

// Soldier of player 0 that has already eaten what it carried (the source is placed afterwards).
std::uint32_t hungry_soldier(World& w, const WorldParams& p, std::int32_t x, std::int32_t y) {
    const auto s = w.spawn_unit(0, kSoldier, {x, y});
    const auto& st = p.unit_types[kSoldier].supply;
    run(w, st.rations * st.ration_ticks + 2);
    REQUIRE(supply_of(w, s).rations == 0);
    return s;
}

}  // namespace

TEST_CASE("Plunder: the troop without rations empties the enemy farm next to it") {
    const WorldParams p = foraging_world();
    World w(p);
    const auto s = hungry_soldier(w, p, 49, 50);
    const auto farm = *w.spawn_building(1, kFarm, {50, 50}, true);
    const auto amount = [&] { return w.registry().get<realms::sim::ResourceNode>(ent(farm)).amount; };
    const std::int32_t before = amount();
    run(w, 5);
    CHECK(supply_of(w, s).rations > 0);
    CHECK(amount() < before);
    CHECK(w.supply().pillaged_from(1) > 0);
}

TEST_CASE("Plunder: next to the rival's food store, it takes their food") {
    const WorldParams p = foraging_world();
    World w(p);
    const auto s = hungry_soldier(w, p, 49, 51);
    w.spawn_building(1, kCenter, {50, 50}, true);
    w.set_stock(1, stock(100, 0, 0, 0));
    run(w, 3);
    CHECK(supply_of(w, s).rations == kRations);
    CHECK(w.player_state(1).stock[0] == 100 - kRations);
}

TEST_CASE("Foraging: in the forest, free but much more slowly") {
    WorldParams p = foraging_world();
    p.unit_types[kSoldier].supply.ration_ticks = 400;  // so that it does not eat at once what it hunts
    World w(p);
    const auto s = hungry_soldier(w, p, 51, 50);
    for (std::int32_t y = 48; y <= 52; ++y) {
        w.spawn_node(kTree, {52, y});
    }
    run(w, 10);
    CHECK(supply_of(w, s).rations <= 1);
    run(w, 100);
    CHECK(supply_of(w, s).rations >= 2);   // one every 50 ticks
    CHECK(supply_of(w, s).rations <= 3);
}

TEST_CASE("Foraging: on the march or disabled, there is no foraging") {
    SUBCASE("turned off") {
        WorldParams p = foraging_world();
        p.supply.forage = false;
        World w(p);
        const auto s = hungry_soldier(w, p, 49, 50);
        w.spawn_building(1, kFarm, {50, 50}, true);
        run(w, 5);
        CHECK(supply_of(w, s).rations == 0);
    }
    SUBCASE("on the march") {
        const WorldParams p = foraging_world();
        World w(p);
        const auto s = hungry_soldier(w, p, 49, 50);
        w.spawn_building(1, kFarm, {50, 50}, true);
        w.issue(move_order(w.tick(), {s}, {49, 120}));
        run(w, 5);
        CHECK(supply_of(w, s).rations == 0);
    }
}
