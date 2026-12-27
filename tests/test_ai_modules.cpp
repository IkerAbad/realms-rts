// Tests of the AI modules that think better ("normal" profile), each one
// separately on a flat map: AiSystem::think is called and its orders are inspected.

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <vector>

#include <doctest/doctest.h>

#include "sim/ai.hpp"
#include "sim/world.hpp"
#include "test_helpers.hpp"

using realms::sim::AiBehavior;
using realms::sim::AiParams;
using realms::sim::AiSystem;
using realms::sim::Command;
using realms::sim::CommandType;
using realms::sim::World;
using realms::sim::WorldParams;
using namespace realms::test;

namespace {

constexpr realms::sim::PlayerId kAi = 1;
constexpr realms::sim::PlayerId kRival = 0;
// Player 1 decides on the ticks with tick % 20 == 1.
constexpr realms::sim::Tick kThinkTick = 1;

WorldParams flat_two_players() {
    WorldParams p = test_world_params(0, 16);
    p.map.bands = {{realms::sim::kElevationRange, 1}};
    p.demo.player = 1;  // two players
    return p;
}

// Orders of a single module of the "normal" profile (index 1 of test_ai_params).
std::vector<Command> think_with(const World& world, std::vector<AiBehavior> behaviors) {
    AiParams params = test_ai_params();
    params.profiles[1].behaviors = std::move(behaviors);
    AiSystem ai(params, realms::sim::SupplyParams{}, {{kAi, 1}});
    std::vector<Command> out;
    ai.think(world.registry(), world.economy(), world.movement().grid(), kThinkTick, out);
    return out;
}

// AI base: town centre (gives room) and barracks finished, and money to spare.
void ai_base(World& world) {
    world.spawn_building(kAi, kCenter, {150, 150}, true);
    world.spawn_building(kAi, kBarracks, {160, 150}, true);
    world.set_stock(kAi, stock(1000, 1000, 1000, 1000));
}

}  // namespace

TEST_CASE("Normal AI: the army is chosen against what the rival has") {
    WorldParams p = flat_two_players();
    // Archers very effective against infantry: against soldiers the archer pays off.
    p.unit_types[kArcher].combat.bonus[kClassInfantry] = 20;

    SUBCASE("against an army of soldiers, archers") {
        World world(p);
        ai_base(world);
        for (std::int32_t i = 0; i < 8; ++i) {
            world.spawn_unit(kRival, kSoldier, {60 + i, 60});
        }
        world.step();
        const auto out = think_with(world, {AiBehavior::ArmyCounter});
        REQUIRE(out.size() == 1);
        CHECK(out[0].type == CommandType::Train);
        CHECK(out[0].kind == kArcher);
    }
    SUBCASE("with no armed enemy units, whatever brings down buildings soonest") {
        World world(p);
        ai_base(world);
        world.spawn_building(kRival, kHouse, {60, 60}, true);
        world.spawn_unit(kRival, kVillager, {70, 60});  // unarmed: does not count as army
        world.step();
        // Soldier against house: 5 - 3 = 2 per blow; archer: 4 - 8 < 0, the minimum, 1.
        const auto out = think_with(world, {AiBehavior::ArmyCounter});
        REQUIRE(out.size() == 1);
        CHECK(out[0].kind == kSoldier);
    }
}

TEST_CASE("Normal AI: fire concentrated on the armed enemy that falls soonest") {
    World world(flat_two_players());
    ai_base(world);
    const auto a = world.spawn_unit(kAi, kSoldier, {100, 100});
    const auto b = world.spawn_unit(kAi, kSoldier, {100, 101});
    // The enemy soldier is closer, but the archer falls in 6 blows (30 / 5) and the
    // soldier in 10 (40 / (5 - 1)).
    const auto soldier = world.spawn_unit(kRival, kSoldier, {102, 100});
    const auto archer = world.spawn_unit(kRival, kArcher, {104, 101});
    const auto villager = world.spawn_unit(kRival, kVillager, {101, 102});  // desarmado: no es prioridad
    Command c;
    c.player = kAi;
    c.type = CommandType::AttackMove;
    c.units = {a, b};
    c.target = {110, 100};
    world.issue(c);
    world.step();

    const auto out = think_with(world, {AiBehavior::FocusFire});
    REQUIRE_FALSE(out.empty());
    for (const Command& o : out) {
        CHECK(o.type == CommandType::Attack);
        CHECK(o.object == archer);
        CHECK(o.object != soldier);
        CHECK(o.object != villager);
    }
    std::vector<std::uint32_t> attackers;
    for (const Command& o : out) {
        attackers.insert(attackers.end(), o.units.begin(), o.units.end());
    }
    std::ranges::sort(attackers);
    CHECK(attackers == std::vector<std::uint32_t>{std::min(a, b), std::max(a, b)});
}

TEST_CASE("Normal AI: it attacks when its strength exceeds the enemy's, and not before") {
    SUBCASE("eight soldiers against two: it attacks the enemy building") {
        World world(flat_two_players());
        ai_base(world);
        for (std::int32_t i = 0; i < 8; ++i) {
            world.spawn_unit(kAi, kSoldier, {145, 140 + i});
        }
        world.spawn_unit(kRival, kSoldier, {60, 60});
        world.spawn_unit(kRival, kSoldier, {61, 60});
        world.spawn_building(kRival, kHouse, {50, 50}, true);
        world.step();
        const auto out = think_with(world, {AiBehavior::AttackStrength});
        REQUIRE(out.size() == 1);
        CHECK(out[0].type == CommandType::AttackMove);
        CHECK(out[0].units.size() == 8);
        CHECK(out[0].target == realms::sim::TileCoord{51, 51});  // centre of the house
    }
    SUBCASE("eight soldiers against twenty: it waits") {
        World world(flat_two_players());
        ai_base(world);
        for (std::int32_t i = 0; i < 8; ++i) {
            world.spawn_unit(kAi, kSoldier, {145, 140 + i});
        }
        for (std::int32_t i = 0; i < 20; ++i) {
            world.spawn_unit(kRival, kSoldier, {60 + i % 10, 60 + i / 10});
        }
        world.step();
        CHECK(think_with(world, {AiBehavior::AttackStrength}).empty());
    }
}

TEST_CASE("Normal AI: units left on their own far from home do not stand still") {
    WorldParams p = flat_two_players();
    SUBCASE("with no army on campaign, they carry on towards the enemy town centre") {
        World world(p);
        ai_base(world);
        std::vector<std::uint32_t> stranded;
        for (std::int32_t i = 0; i < 3; ++i) {
            stranded.push_back(world.spawn_unit(kAi, kSoldier, {70, 60 + i}));
        }
        world.spawn_building(kRival, kCenter, {50, 50}, true);
        world.step();
        const auto out = think_with(world, {AiBehavior::AttackStrength});
        REQUIRE(out.size() == 1);
        CHECK(out[0].type == CommandType::AttackMove);
        CHECK(out[0].target == realms::sim::TileCoord{51, 51});  // centre of the enemy town centre
        std::vector<std::uint32_t> units = out[0].units;
        std::ranges::sort(units);
        CHECK(units == stranded);
    }
    SUBCASE("with an army on campaign, they join it") {
        World world(p);
        ai_base(world);
        const auto loose = world.spawn_unit(kAi, kSoldier, {100, 100});
        const auto a = world.spawn_unit(kAi, kSoldier, {60, 70});
        const auto b = world.spawn_unit(kAi, kSoldier, {62, 70});
        world.spawn_building(kRival, kCenter, {50, 50}, true);
        Command c;
        c.player = kAi;
        c.type = CommandType::AttackMove;
        c.units = {a, b};
        c.target = {51, 51};
        world.issue(c);
        world.step();
        const auto out = think_with(world, {AiBehavior::AttackStrength});
        REQUIRE(out.size() == 1);
        CHECK(out[0].type == CommandType::AttackMove);
        CHECK(out[0].units == std::vector<std::uint32_t>{loose});
        // Towards the centre of the army on campaign, not to the target.
        CHECK(out[0].target != realms::sim::TileCoord{51, 51});
        CHECK(std::abs(out[0].target.x - 61) <= 1);
        CHECK(std::abs(out[0].target.y - 70) <= 1);
    }
}

TEST_CASE("Normal AI: it does not reorder those with enemies in sight") {
    // Stopped next to the enemy base they choose a target on their own: reordering them would cut their attack short.
    World world(flat_two_players());
    ai_base(world);
    for (std::int32_t i = 0; i < 3; ++i) {
        world.spawn_unit(kAi, kSoldier, {55, 50 + i});
    }
    world.spawn_building(kRival, kCenter, {50, 50}, true);
    world.step();
    CHECK(think_with(world, {AiBehavior::AttackStrength}).empty());
}

TEST_CASE("Normal AI: it retreats from a lost battle") {
    World world(flat_two_players());
    ai_base(world);
    const auto a = world.spawn_unit(kAi, kSoldier, {60, 64});
    const auto b = world.spawn_unit(kAi, kSoldier, {61, 64});
    for (std::int32_t i = 0; i < 10; ++i) {
        world.spawn_unit(kRival, kSoldier, {56 + i, 58});
    }
    Command c;
    c.player = kAi;
    c.type = CommandType::AttackMove;
    c.units = {a, b};
    c.target = {60, 50};
    world.issue(c);
    world.step();

    const auto out = think_with(world, {AiBehavior::AttackStrength});
    REQUIRE(out.size() == 1);
    CHECK(out[0].type == CommandType::Move);
    CHECK(out[0].target == realms::sim::TileCoord{151, 151});  // centre of the town centre
    std::vector<std::uint32_t> units = out[0].units;
    std::ranges::sort(units);
    CHECK(units == std::vector<std::uint32_t>{std::min(a, b), std::max(a, b)});
}

TEST_CASE("Normal AI: it sends villagers to put out its burning buildings") {
    World world(flat_two_players());
    const auto house = *world.spawn_building(kAi, kHouse, {120, 120}, true);
    std::vector<std::uint32_t> villagers;
    for (std::int32_t i = 0; i < 5; ++i) {
        villagers.push_back(world.spawn_unit(kAi, kVillager, {110 + i, 110}));
    }
    // Setting it on fire: enemy soldiers attack the house.
    std::vector<std::uint32_t> raiders;
    for (std::int32_t i = 0; i < 3; ++i) {
        raiders.push_back(world.spawn_unit(kRival, kSoldier, {119, 119 + i}));
    }
    world.step();
    Command attack;
    attack.player = kRival;
    attack.type = CommandType::Attack;
    attack.units = raiders;
    attack.object = house;
    world.issue(attack);
    // Until the fire sustains itself (above 200).
    const auto& reg = world.registry();
    for (int t = 0; t < 600 && (!reg.all_of<realms::sim::Fire>(static_cast<entt::entity>(house)) ||
                                reg.get<realms::sim::Fire>(static_cast<entt::entity>(house)).intensity < 300);
         ++t) {
        world.step();
    }
    REQUIRE(world.registry().all_of<realms::sim::Fire>(static_cast<entt::entity>(house)));
    // With the arsonists still next to the house it sends nobody beside it.
    CHECK(think_with(world, {AiBehavior::Extinguish}).empty());
    // They withdraw: now it does.
    Command away;
    away.player = kRival;
    away.type = CommandType::Move;
    away.units = raiders;
    away.target = {60, 60};
    world.issue(away);
    for (int t = 0; t < 100; ++t) {
        world.step();
    }
    REQUIRE(world.registry().all_of<realms::sim::Fire>(static_cast<entt::entity>(house)));
    const auto out = think_with(world, {AiBehavior::Extinguish});
    REQUIRE(out.size() == 1);
    CHECK(out[0].type == CommandType::Extinguish);
    CHECK(out[0].object == house);
    CHECK(out[0].units.size() == 3);  // extinguishers_per_fire of the test profile
}

TEST_CASE("Normal AI: raid against an undefended wooden building, not against a defended one") {
    World world(flat_two_players());
    ai_base(world);
    std::vector<std::uint32_t> riders;
    for (std::int32_t i = 0; i < 3; ++i) {
        riders.push_back(world.spawn_unit(kAi, kSoldier, {145, 140 + i}));
    }
    const auto guarded = *world.spawn_building(kRival, kHouse, {120, 120}, true);  // closer, defended
    for (std::int32_t i = 0; i < 4; ++i) {
        world.spawn_unit(kRival, kSoldier, {118, 118 + i});
    }
    const auto lonely = *world.spawn_building(kRival, kHouse, {60, 60}, true);
    world.step();
    const auto out = think_with(world, {AiBehavior::Raid});
    REQUIRE(out.size() == 1);
    CHECK(out[0].type == CommandType::Attack);
    CHECK(out[0].object == lonely);
    CHECK(out[0].object != guarded);
    std::vector<std::uint32_t> units = out[0].units;
    std::ranges::sort(units);
    CHECK(units == riders);
}

TEST_CASE("Normal AI: it builds the siege workshop once it has barracks") {
    World world(flat_two_players());
    ai_base(world);  // town centre and barracks finished, money to spare
    world.spawn_unit(kAi, kVillager, {150, 145});
    world.step();
    const auto out = think_with(world, {AiBehavior::Workshop});
    REQUIRE(out.size() == 1);
    CHECK(out[0].type == CommandType::Place);
    CHECK(out[0].kind == kWorkshop);
}

TEST_CASE("AI: troops short of rations go back to resupply; those already next to the store wait") {
    WorldParams p = flat_two_players();
    p.unit_types[kSoldier].supply.rations = 10;
    p.unit_types[kSoldier].supply.ration_ticks = 1;  // used up right away
    p.building_types[kCenter].supplies = true;
    p.supply.resupply_radius_tiles = 3;
    p.supply.resupply_interval_ticks = 1000;  // so they do not restock during the test
    p.supply.ration_cost = stock(1, 0, 0, 0);
    World world(p);
    ai_base(world);
    const auto far = world.spawn_unit(kAi, kSoldier, {100, 100});
    const auto near = world.spawn_unit(kAi, kSoldier, {148, 151});
    for (std::int32_t t = 0; t < 8; ++t) {
        world.step();  // 2 of 10 rations left: 20 %
    }
    AiParams params = test_ai_params();
    params.profiles[1].behaviors = {AiBehavior::Resupply};
    params.profiles[1].resupply_percent = 30;
    AiSystem ai(params, p.supply, {{kAi, 1}});
    std::vector<Command> out;
    ai.think(world.registry(), world.economy(), world.movement().grid(), kThinkTick, out);
    REQUIRE(out.size() == 1);
    CHECK(out[0].type == CommandType::Move);
    CHECK(out[0].units == std::vector<std::uint32_t>{far});
    CHECK(out[0].target == realms::sim::TileCoord{151, 151});  // centre of the town centre
    CHECK(std::ranges::find(out[0].units, near) == out[0].units.end());
}

namespace {

// World with baggage (pack mule, type 4) and an AI that uses it.
struct BaggageSetup {
    WorldParams params = flat_two_players();
    AiParams ai = test_ai_params();
    realms::sim::UnitTypeId mule = 0;

    BaggageSetup() {
        realms::sim::UnitType m = params.unit_types[kVillager];
        m.worker = false;
        m.carry_capacity = 0;
        m.convoy_capacity = 20;
        mule = static_cast<realms::sim::UnitTypeId>(params.unit_types.size());
        params.unit_types.push_back(m);
        params.building_types[kCenter].trains.push_back(mule);
        params.building_types[kCenter].supplies = true;
        params.unit_types[kSoldier].supply.rations = 10;
        params.unit_types[kSoldier].supply.ration_ticks = 1;
        params.supply.resupply_radius_tiles = 3;
        params.supply.resupply_interval_ticks = 1000;
        params.supply.ration_cost = stock(1, 0, 0, 0);
        params.supply.convoy_mix = stock(100, 0, 0, 0);
        params.supply.convoy_reach = realms::sim::Fixed::from_ratio(4, 5);
        ai.carrier = mule;
        auto& p = ai.profiles[1];
        p.behaviors = {AiBehavior::Resupply, AiBehavior::Logistics};
        p.resupply_percent = 30;
        p.convoy_carriers = 2;
        p.baggage_offset_tiles = 4;
        p.min_attack_army = 2;
    }

    std::vector<Command> think(const World& world) const {
        AiSystem system(ai, params.supply, {{kAi, 1}});
        std::vector<Command> out;
        system.think(world.registry(), world.economy(), world.movement().grid(), kThinkTick, out);
        return out;
    }
};

const Command* find_order(const std::vector<Command>& out, CommandType type) {
    const auto it = std::ranges::find(out, type, &Command::type);
    return it != out.end() ? &*it : nullptr;
}

}  // namespace

namespace {

// Two AI soldiers on campaign (attack-move far from home).
void field_army(World& world) {
    std::vector<std::uint32_t> ids{world.spawn_unit(kAi, kSoldier, {100, 150}),
                                   world.spawn_unit(kAi, kSoldier, {101, 150})};
    world.step();
    Command am;
    am.type = CommandType::AttackMove;
    am.player = kAi;
    am.units = ids;
    am.target = {60, 150};
    world.issue(am);
}

}  // namespace

TEST_CASE("AI: with the army on campaign and the village complete it trains baggage; the empty one goes home to load") {
    BaggageSetup s;
    s.ai.profiles[1].villager_target = 0;  // village complete
    World world(s.params);
    ai_base(world);
    field_army(world);
    const auto mule = world.spawn_unit(kAi, s.mule, {145, 155});
    world.step();
    const auto out = s.think(world);
    const Command* train = find_order(out, CommandType::Train);
    REQUIRE(train != nullptr);
    CHECK(train->kind == s.mule);
    const Command* convoy = find_order(out, CommandType::Convoy);
    REQUIRE(convoy != nullptr);
    CHECK(convoy->units == std::vector<std::uint32_t>{mule});
}

TEST_CASE("AI: with the village half built it trains no baggage: the town centre is for the villagers") {
    BaggageSetup s;
    s.ai.profiles[1].villager_target = 30;
    World world(s.params);
    ai_base(world);
    field_army(world);
    world.step();
    CHECK(find_order(s.think(world), CommandType::Train) == nullptr);
}

TEST_CASE("AI: the loaded baggage follows the army on campaign from behind; the troops resupply from it") {
    BaggageSetup s;
    World world(s.params);
    ai_base(world);
    world.set_stock(kAi, stock(1000, 0, 0, 0));
    const auto mule = world.spawn_unit(kAi, s.mule, {150, 160});
    world.step();
    world.issue([&] {
        Command c;
        c.type = CommandType::Convoy;
        c.player = kAi;
        c.units = {mule};
        c.object = *world.object_at({150, 150});
        return c;
    }());
    for (std::int32_t t = 0; t < 300; ++t) {
        world.step();
    }
    REQUIRE(world.registry().get<realms::sim::Carrier>(static_cast<entt::entity>(mule)).load[0] == 20);
    // Army on campaign far from the base, advancing towards the enemy.
    std::vector<std::uint32_t> army;
    for (std::int32_t i = 0; i < 3; ++i) {
        army.push_back(world.spawn_unit(kAi, kSoldier, {100 + i, 100}));
    }
    Command go;
    go.type = CommandType::AttackMove;
    go.player = kAi;
    go.units = army;
    go.target = {60, 60};
    world.issue(go);
    world.step();
    const auto out = s.think(world);
    const auto follows = std::ranges::find_if(out, [&](const Command& c) {
        return c.type == CommandType::Move && c.units == std::vector<std::uint32_t>{mule};
    });
    REQUIRE(follows != out.end());
    // Behind the army, towards the base: closer to the base than the army.
    CHECK(follows->target.x > 101);
    CHECK(follows->target.y > 100);
}

TEST_CASE("AI: the raid goes after the unescorted enemy baggage before burning") {
    BaggageSetup s;
    s.ai.profiles[1].behaviors = {AiBehavior::Raid};
    World world(s.params);
    ai_base(world);
    for (std::int32_t i = 0; i < 3; ++i) {
        world.spawn_unit(kAi, kSoldier, {145, 140 + i});
    }
    world.spawn_building(kRival, kHouse, {120, 120}, true);   // closer, undefended
    const auto mule = world.spawn_unit(kRival, s.mule, {60, 60});  // far, unescorted
    world.step();
    const auto out = s.think(world);
    REQUIRE(out.size() == 1);
    CHECK(out[0].type == CommandType::Attack);
    CHECK(out[0].object == mule);
}

TEST_CASE("AI: with a camp in use and enough in its store, it assembles the siege engine there") {
    BaggageSetup s;
    // Test camp (a copy of the house) that assembles rams with its store.
    realms::sim::BuildingType camp = s.params.building_types[kHouse];
    camp.supplies = true;
    camp.store_capacity = 500;
    camp.store_target = stock(0, 200, 0, 0, 50);
    camp.trains = {kRam};
    camp.population = 0;
    const auto camp_type = static_cast<realms::sim::BuildingTypeId>(s.params.building_types.size());
    s.params.building_types.push_back(camp);
    s.ai.camp = camp_type;
    s.ai.siege_engine = kRam;
    s.ai.profiles[1].behaviors = {AiBehavior::Logistics};
    s.ai.profiles[1].siege_engines = 1;
    World world(s.params);
    ai_base(world);
    REQUIRE(world.spawn_building(kAi, camp_type, {100, 100}, true));
    world.step();  // the finished camp receives its store (empty)
    CHECK(std::ranges::none_of(s.think(world), [](const Command& o) { return o.type == CommandType::Train && o.kind == kRam; }));
    // With what the ram costs in the camp's store, it assembles it there.
    s.params.unit_types[kRam].cost = stock(0, 0, 0, 0, 0);
    World world2(s.params);
    ai_base(world2);
    const auto c2 = *world2.spawn_building(kAi, camp_type, {100, 100}, true);
    world2.step();
    const auto out = s.think(world2);
    const auto it = std::ranges::find_if(out, [](const Command& o) { return o.type == CommandType::Train; });
    REQUIRE(it != out.end());
    CHECK(it->object == c2);
    CHECK(it->kind == kRam);
}

TEST_CASE("AI: with fog and without knowing the enemy, it sends an explorer to the unexplored") {
    WorldParams p = flat_two_players();
    p.vision.enabled = true;
    p.vision.interval_ticks = 1;
    p.vision.day_ticks = 1000;
    p.vision.night_sight_percent = 100;
    p.building_types[kCenter].sight_tiles = 6;
    World world(p);
    ai_base(world);
    REQUIRE(world.spawn_building(kRival, kCenter, {40, 40}, true));  // far: it does not see it
    const auto soldier = world.spawn_unit(kAi, kSoldier, {150, 156});
    world.step();
    AiParams params = test_ai_params();
    params.profiles[1].behaviors = {AiBehavior::Explore};
    params.profiles[1].scouts = 1;
    params.profiles[1].explore_step_tiles = 12;
    AiSystem ai(params, p.supply, {{kAi, 1}});
    std::vector<Command> out;
    ai.think(world.registry(), world.economy(), world.movement().grid(), kThinkTick, out, &world.vision());
    REQUIRE(out.size() == 1);
    CHECK(out[0].type == CommandType::Move);
    CHECK(out[0].units == std::vector<std::uint32_t>{soldier});
    CHECK_FALSE(world.vision().explored(kAi, out[0].target));
    // Without fog it knows where the enemy is: nobody explores.
    std::vector<Command> none;
    ai.think(world.registry(), world.economy(), world.movement().grid(), kThinkTick, none);
    CHECK(none.empty());
}

TEST_CASE("AI: facing a closed enclosure it breaches the nearest wall; if there is a way through, it does not") {
    WorldParams p = flat_two_players();
    p.unit_types[kSoldier].climbs = true;
    realms::sim::BuildingType wall = p.building_types[kHouse];
    wall.size = 1;
    wall.population = 0;
    wall.material = realms::sim::Material::Stone;
    wall.climbable = true;
    const auto wall_type = static_cast<realms::sim::BuildingTypeId>(p.building_types.size());
    p.building_types.push_back(wall);

    const auto ring = [&](World& world, bool gap) {
        // Rival's town centre at (60, 60)-(62, 62), surrounded at 2 tiles.
        world.spawn_building(kRival, kCenter, {60, 60}, true);
        for (std::int32_t i = 57; i <= 65; ++i) {
            for (const realms::sim::TileCoord t : {realms::sim::TileCoord{i, 57}, realms::sim::TileCoord{i, 65},
                                                realms::sim::TileCoord{57, i}, realms::sim::TileCoord{65, i}}) {
                if (gap && t == realms::sim::TileCoord{61, 65}) {
                    continue;
                }
                world.spawn_building(kRival, wall_type, t, true);
            }
        }
    };
    const auto army = [&](World& world) {
        std::vector<std::uint32_t> ids;
        for (std::int32_t i = 0; i < 3; ++i) {
            ids.push_back(world.spawn_unit(kAi, kSoldier, {61 + i, 72}));
        }
        ids.push_back(world.spawn_unit(kAi, kRam, {60, 73}));
        return ids;
    };

    SUBCASE("closed: the ram strikes the wall and the infantry climbs it") {
        World world(p);
        ai_base(world);
        ring(world, false);
        army(world);
        world.step();
        AiParams params = test_ai_params();
        params.profiles[1].behaviors = {AiBehavior::Assault};
        params.ladder_cost = stock(0, 15, 0, 0);
        AiSystem ai(params, realms::sim::SupplyParams{}, {{kAi, 1}});
        std::vector<Command> out;
        ai.think(world.registry(), world.economy(), world.movement().grid(), kThinkTick, out);
        const auto attack = std::ranges::find(out, CommandType::Attack, &Command::type);
        const auto climb = std::ranges::find(out, CommandType::Climb, &Command::type);
        REQUIRE(attack != out.end());
        REQUIRE(climb != out.end());
        CHECK(attack->units.size() == 1);  // the ram
        CHECK(climb->units.size() == 3);   // the soldiers
        CHECK(attack->object == climb->object);
        // A stretch of the south side, the one nearest to the army.
        const auto& f = world.registry().get<realms::sim::Footprint>(static_cast<entt::entity>(climb->object));
        CHECK(f.origin.y == 65);
    }
    SUBCASE("with a gap: it gets there, no breach is needed") {
        World world(p);
        ai_base(world);
        ring(world, true);
        army(world);
        world.step();
        CHECK(think_with(world, {AiBehavior::Assault}).empty());
    }
}

TEST_CASE("AI: hungry far from home, it pillages the undefended enemy farm; defended, it does not") {
    WorldParams p = flat_two_players();
    p.unit_types[kSoldier].supply.rations = 10;
    p.unit_types[kSoldier].supply.ration_ticks = 1;
    p.building_types[kCenter].supplies = true;
    p.supply.resupply_radius_tiles = 3;
    p.supply.resupply_interval_ticks = 1000;
    p.supply.ration_cost = stock(1, 0, 0, 0);
    p.supply.forage = true;
    p.supply.forage_reach_tiles = 2;
    const auto orders = [&](bool guarded) {
        World world(p);
        ai_base(world);  // the AI base is at (150, 150): far away
        world.spawn_building(kRival, kFarm, {60, 60}, true);
        const auto s = world.spawn_unit(kAi, kSoldier, {70, 61});
        if (guarded) {
            world.spawn_unit(kRival, kSoldier, {58, 58});
        }
        for (std::int32_t t = 0; t < 8; ++t) {
            world.step();
        }
        AiParams params = test_ai_params();
        params.profiles[1].behaviors = {AiBehavior::Resupply};
        params.profiles[1].resupply_percent = 30;
        AiSystem ai(params, p.supply, {{kAi, 1}});
        std::vector<Command> out;
        ai.think(world.registry(), world.economy(), world.movement().grid(), kThinkTick, out);
        return std::pair{out, s};
    };
    const auto [free_out, s] = orders(false);
    REQUIRE(free_out.size() == 1);
    CHECK(free_out[0].type == CommandType::Move);
    CHECK(free_out[0].units == std::vector<std::uint32_t>{s});
    CHECK(std::max(std::abs(free_out[0].target.x - 61), std::abs(free_out[0].target.y - 61)) <= 1);  // to the farm
    const auto [guarded_out, s2] = orders(true);
    // Defended: it goes back home to resupply.
    REQUIRE(guarded_out.size() == 1);
    CHECK(guarded_out[0].target == realms::sim::TileCoord{151, 151});
    (void)s2;
}

TEST_CASE("AI: medical: it builds the post, gives it a nurse and a surgeon and sends it the wounded") {
    WorldParams p = flat_two_players();
    for (auto& u : p.unit_types) {
        u.treatable = !u.combat.buildings_only;
    }
    realms::sim::UnitType surgeon = p.unit_types[kVillager];
    surgeon.worker = false;
    surgeon.care_skill = 250;
    const auto surgeon_type = static_cast<realms::sim::UnitTypeId>(p.unit_types.size());
    p.unit_types.push_back(surgeon);
    realms::sim::BuildingType post = p.building_types[kHouse];
    post.population = 0;
    post.beds = 4;
    post.nurses = 1;
    post.care_percent = 100;
    post.heal_to_percent = 100;
    post.trains = {surgeon_type};
    const auto post_type = static_cast<realms::sim::BuildingTypeId>(p.building_types.size());
    p.building_types.push_back(post);
    AiParams params = test_ai_params();
    params.medical_post = post_type;
    params.surgeon = surgeon_type;
    params.profiles[1].behaviors = {AiBehavior::Medicine};
    params.profiles[1].medical_min_army = 2;
    params.profiles[1].wounded_percent = 50;
    params.profiles[1].surgeons = 1;
    const auto think = [&](const World& world) {
        AiSystem ai(params, realms::sim::SupplyParams{}, {{kAi, 1}});
        std::vector<Command> out;
        ai.think(world.registry(), world.economy(), world.movement().grid(), kThinkTick, out);
        return out;
    };

    SUBCASE("no post and with an army: it builds one") {
        World world(p);
        ai_base(world);
        world.spawn_unit(kAi, kVillager, {140, 140});
        world.spawn_unit(kAi, kSoldier, {145, 140});
        world.spawn_unit(kAi, kSoldier, {146, 140});
        world.step();
        const auto out = think(world);
        const auto place = std::ranges::find(out, CommandType::Place, &Command::type);
        REQUIRE(place != out.end());
        CHECK(place->kind == post_type);
    }
    SUBCASE("with a post: nurse, surgeon and the wounded who are not fighting") {
        World world(p);
        ai_base(world);
        const auto post_id = *world.spawn_building(kAi, post_type, {140, 150}, true);
        const auto villager = world.spawn_unit(kAi, kVillager, {140, 140});
        const auto hurt = world.spawn_unit(kAi, kSoldier, {145, 140});
        const auto fine = world.spawn_unit(kAi, kSoldier, {146, 140});
        world.step();
        // Wound the first one: an enemy strikes it until it is below half.
        const auto foe = world.spawn_unit(kRival, kSoldier, {145, 141});
        Command atk;
        atk.type = CommandType::Attack;
        atk.player = kRival;
        atk.units = {foe};
        atk.object = hurt;
        world.issue(atk);
        const auto& h = world.registry().get<realms::sim::Health>(static_cast<entt::entity>(hurt));
        for (int t = 0; t < 2000 && h.hp * 2 >= h.max_hp; ++t) {
            world.step();
        }
        REQUIRE(h.hp * 2 < h.max_hp);
        REQUIRE(h.hp > 0);
        // The enemy out; the wounded one stops fighting.
        Command away = move_order(world.tick(), {foe}, {30, 30});
        away.player = kRival;
        world.issue(away);
        Command stop;
        stop.type = CommandType::Stop;
        stop.player = kAi;
        stop.units = {hurt};
        world.issue(stop);
        for (int t = 0; t < 60; ++t) {
            world.step();
        }
        const auto out = think(world);
        const auto tend = std::ranges::find(out, CommandType::Tend, &Command::type);
        const auto train = std::ranges::find(out, CommandType::Train, &Command::type);
        const auto treat = std::ranges::find(out, CommandType::Treat, &Command::type);
        REQUIRE(tend != out.end());
        CHECK(tend->units == std::vector<std::uint32_t>{villager});
        REQUIRE(train != out.end());
        CHECK(train->kind == surgeon_type);
        CHECK(train->object == post_id);
        REQUIRE(treat != out.end());
        CHECK(treat->units == std::vector<std::uint32_t>{hurt});
        CHECK(std::ranges::find(treat->units, fine) == treat->units.end());
    }
}

// --- War with fog (D2) -------------------------------------------------------

namespace {

WorldParams foggy(std::int32_t start_tick) {
    WorldParams p = flat_two_players();
    p.vision.enabled = true;
    p.vision.interval_ticks = 1;
    p.vision.day_ticks = 1000;
    p.vision.night_ticks = 1000;
    p.vision.twilight_ticks = 0;
    p.vision.night_sight_percent = 50;
    p.vision.start_tick = start_tick;
    p.building_types[kCenter].sight_tiles = 6;
    return p;
}

std::vector<Command> think_fog(const World& world, AiParams params) {
    AiSystem ai(params, realms::sim::SupplyParams{}, {{kAi, 1}});
    std::vector<Command> out;
    ai.think(world.registry(), world.economy(), world.movement().grid(), kThinkTick, out, &world.vision());
    return out;
}

}  // namespace

TEST_CASE("AI: at night it attacks with less advantage than by day") {
    const auto attacks = [](std::int32_t start_tick) {
        World world(foggy(start_tick));
        ai_base(world);
        for (std::int32_t i = 0; i < 7; ++i) {
            world.spawn_unit(kAi, kSoldier, {145, 140 + i});
        }
        world.spawn_unit(kAi, kSoldier, {60, 62});  // lookout next to the enemy army
        for (std::int32_t i = 0; i < 7; ++i) {
            world.spawn_unit(kRival, kSoldier, {60 + i % 2, 60 + i / 4});
        }
        world.spawn_building(kRival, kHouse, {50, 50}, true);
        world.step();
        AiParams params = test_ai_params();
        params.profiles[1].behaviors = {AiBehavior::AttackStrength};
        params.profiles[1].attack_ratio_percent = 130;
        params.profiles[1].night_attack_ratio_percent = 110;
        const auto out = think_fog(world, params);
        return std::ranges::any_of(out, [](const Command& c) { return c.type == CommandType::AttackMove; });
    };
    CHECK_FALSE(attacks(0));  // by day: 8 against 7 (114 %) is not enough
    CHECK(attacks(1000));     // at night, it is
}

TEST_CASE("AI: an ambush of ranged units in a forest clearing, on the enemy's way") {
    World world(foggy(0));
    ai_base(world);
    world.spawn_building(kRival, kCenter, {100, 150}, true);
    world.spawn_unit(kAi, kSoldier, {104, 152});  // lookout: the enemy centre is seen
    // Forest 25 tiles from the base, towards the enemy, with a clearing in the middle and a
    // trail to the east to reach it.
    for (std::int32_t y = 145; y <= 157; ++y) {
        for (std::int32_t x = 120; x <= 132; ++x) {
            const bool clearing = std::abs(x - 126) <= 1 && std::abs(y - 151) <= 1;
            const bool path = y == 151 && x > 126;
            if (!clearing && !path) {
                world.spawn_node(kTree, {x, y});
            }
        }
    }
    std::vector<std::uint32_t> archers;
    for (std::int32_t i = 0; i < 5; ++i) {
        archers.push_back(world.spawn_unit(kAi, kArcher, {146, 145 + i}));
    }
    world.step();
    AiParams params = test_ai_params();
    params.profiles[1].behaviors = {AiBehavior::Ambush};
    params.profiles[1].ambush_size = 4;
    params.profiles[1].ambush_distance_tiles = 25;
    params.profiles[1].ambush_min_trees = 15;
    params.profiles[1].ambush_wood_tiles = 3;
    params.profiles[1].ambush_search_tiles = 8;
    const auto out = think_fog(world, params);
    const auto go = std::ranges::find(out, CommandType::Move, &Command::type);
    const auto hold = std::ranges::find(out, CommandType::SetStance, &Command::type);
    REQUIRE(go != out.end());
    REQUIRE(hold != out.end());
    CHECK(go->units.size() == 4);
    CHECK(hold->units == go->units);
    CHECK(std::abs(go->target.x - 126) <= 1);  // in the clearing
    CHECK(std::abs(go->target.y - 151) <= 1);
    // Without fog there is no ambush.
    AiSystem plain(params, realms::sim::SupplyParams{}, {{kAi, 1}});
    std::vector<Command> none;
    plain.think(world.registry(), world.economy(), world.movement().grid(), kThinkTick, none);
    CHECK(none.empty());
}

TEST_CASE("AI: with the enemy located, the explorer keeps watching around their base") {
    World world(foggy(0));
    ai_base(world);
    world.spawn_building(kRival, kCenter, {100, 150}, true);
    const auto scout = world.spawn_unit(kAi, kSoldier, {104, 152});
    world.step();
    AiParams params = test_ai_params();
    params.profiles[1].behaviors = {AiBehavior::Explore};
    params.profiles[1].scouts = 1;
    params.profiles[1].patrol_radius_tiles = 15;
    const auto out = think_fog(world, params);
    REQUIRE(out.size() == 1);
    CHECK(out[0].units == std::vector<std::uint32_t>{scout});
    CHECK(std::max(std::abs(out[0].target.x - 101), std::abs(out[0].target.y - 151)) == 15);
    CHECK_FALSE(world.vision().sees_footprint(kAi, realms::sim::Footprint{out[0].target, 1}));
    // Without a patrol, the explorer becomes a troop again.
    params.profiles[1].patrol_radius_tiles = 0;
    CHECK(think_fog(world, params).empty());
}

TEST_CASE("AI: it builds towers towards the enemy and, if the base is attacked, garrisons them") {
    WorldParams p = flat_two_players();
    realms::sim::BuildingType t = p.building_types[kHouse];
    t.size = 1;
    t.population = 0;
    t.garrison = 2;
    const auto tower = static_cast<realms::sim::BuildingTypeId>(p.building_types.size());
    p.building_types.push_back(t);
    AiParams params = test_ai_params();
    params.tower = tower;
    params.profiles[1].behaviors = {AiBehavior::Towers};
    params.profiles[1].towers = 1;
    params.profiles[1].tower_offset_tiles = 10;
    const auto think = [&](const World& world) {
        AiSystem ai(params, realms::sim::SupplyParams{}, {{kAi, 1}});
        std::vector<Command> out;
        ai.think(world.registry(), world.economy(), world.movement().grid(), kThinkTick, out);
        return out;
    };
    SUBCASE("calm: the tower, towards the enemy") {
        World world(p);
        ai_base(world);
        world.spawn_unit(kAi, kVillager, {145, 145});
        world.spawn_building(kRival, kCenter, {60, 150}, true);
        world.step();
        const auto out = think(world);
        const auto place = std::ranges::find(out, CommandType::Place, &Command::type);
        REQUIRE(place != out.end());
        CHECK(place->kind == tower);
        CHECK(place->target.x < 151);  // west of the base, on the enemy's side
    }
    SUBCASE("base attacked: the ranged units to the tower") {
        World world(p);
        ai_base(world);
        const auto t_id = *world.spawn_building(kAi, tower, {146, 150}, true);
        const auto a = world.spawn_unit(kAi, kArcher, {147, 147});
        const auto b = world.spawn_unit(kAi, kArcher, {148, 147});
        world.spawn_unit(kAi, kArcher, {149, 147});
        world.spawn_unit(kRival, kSoldier, {145, 155});  // at the base
        world.step();
        const auto out = think(world);
        const auto gar = std::ranges::find(out, CommandType::Garrison, &Command::type);
        REQUIRE(gar != out.end());
        CHECK(gar->object == t_id);
        CHECK(gar->units.size() == 2);  // the places there are
        (void)a;
        (void)b;
    }
}

// --- Morale and formations (D3) -------------------------------------------------------

namespace {

WorldParams formed() {
    WorldParams p = flat_two_players();
    p.formation.enabled = true;
    p.formation.min_members = 1;
    p.formation.cohesion_radius = realms::sim::Fixed::from_int(3);
    p.formation.spacing = realms::sim::Fixed::from_int(1);
    return p;
}

AiParams tactics_params() {
    AiParams params = test_ai_params();
    params.cavalry_class = kClassArcher;  // in the test, the enemy archer plays the rider
    params.profiles[1].behaviors = {AiBehavior::Tactics};
    params.profiles[1].formation_engage_tiles = 8;
    return params;
}

std::uint8_t form_kind(realms::sim::FormationKind k) {
    return static_cast<std::uint8_t>(realms::sim::kFormationBase + static_cast<std::uint8_t>(k));
}

}  // namespace

TEST_CASE("AI: on campaign it marches in column; facing the enemy, a line of ranged units and a square against cavalry") {
    World world(formed());
    ai_base(world);
    const auto marching = world.spawn_unit(kAi, kSoldier, {100, 100});
    const auto archer = world.spawn_unit(kAi, kArcher, {60, 62});
    const auto pike = world.spawn_unit(kAi, kSoldier, {61, 62});
    const auto at_home = world.spawn_unit(kAi, kSoldier, {148, 148});
    world.spawn_unit(kRival, kArcher, {60, 66});  // enemy "cavalry" 4 tiles away
    world.step();
    AiSystem ai(tactics_params(), realms::sim::SupplyParams{}, {{kAi, 1}});
    std::vector<Command> out;
    ai.think(world.registry(), world.economy(), world.movement().grid(), kThinkTick, out);
    const auto ordered = [&](std::uint32_t id, realms::sim::FormationKind k) {
        return std::ranges::any_of(out, [&](const Command& c) {
            return c.type == CommandType::SetStance && c.kind == form_kind(k) &&
                   std::ranges::find(c.units, id) != c.units.end();
        });
    };
    CHECK(ordered(marching, realms::sim::FormationKind::Column));
    CHECK(ordered(archer, realms::sim::FormationKind::Line));
    CHECK(ordered(pike, realms::sim::FormationKind::Square));
    CHECK_FALSE(ordered(at_home, realms::sim::FormationKind::Column));  // at home, no formation
}

TEST_CASE("AI: a blacksmith with villagers to spare; once finished, it researches for its army") {
    WorldParams p = flat_two_players();
    realms::sim::UpgradeType up;
    up.at = kWorkshop;  // in the test, the workshop plays the blacksmith
    up.cost = stock(0, 0, 0, 10);
    up.research_ticks = 10;
    up.classes = 1U << kClassInfantry;
    up.attack_melee = 1;
    p.upgrades.push_back(up);
    AiParams params = test_ai_params();
    params.forge = kWorkshop;
    params.profiles[1].behaviors = {AiBehavior::Forge};
    params.profiles[1].forge_at_villagers = 2;
    const auto think = [&](const World& world) {
        AiSystem ai(params, realms::sim::SupplyParams{}, {{kAi, 1}});
        std::vector<Command> out;
        ai.think(world.registry(), world.economy(), world.movement().grid(), kThinkTick, out);
        return out;
    };
    SUBCASE("no blacksmith: it builds one") {
        World world(p);
        ai_base(world);
        world.spawn_unit(kAi, kVillager, {145, 145});
        world.spawn_unit(kAi, kVillager, {146, 145});
        world.step();
        const auto out = think(world);
        const auto place = std::ranges::find(out, CommandType::Place, &Command::type);
        REQUIRE(place != out.end());
        CHECK(place->kind == kWorkshop);
    }
    SUBCASE("with a blacksmith: it researches") {
        World world(p);
        ai_base(world);
        const auto forge_id = *world.spawn_building(kAi, kWorkshop, {140, 150}, true);
        world.step();
        const auto out = think(world);
        const auto research = std::ranges::find(out, CommandType::Research, &Command::type);
        REQUIRE(research != out.end());
        CHECK(research->object == forge_id);
        CHECK(research->kind == 0);
    }
}

TEST_CASE("AI: if the morale of its army on campaign wavers, it retreats before routing") {
    WorldParams p = flat_two_players();
    p.morale.enabled = true;
    p.morale.interval_ticks = 1000;  // so it does not touch it during the test
    p.morale.rout_below = 250;
    p.morale.rally_above = 600;
    for (auto& u : p.unit_types) {
        u.morale_resolve = u.worker ? 0 : 100;
    }
    const auto retreats = [&](std::int32_t morale) {
        World world(p);
        ai_base(world);
        std::vector<std::uint32_t> ids;
        for (std::int32_t i = 0; i < 4; ++i) {
            ids.push_back(world.spawn_unit(kAi, kSoldier, {60 + i, 60}));
        }
        world.spawn_unit(kRival, kSoldier, {62, 64});  // armed enemy nearby, much weaker
        world.step();
        Command am;
        am.type = CommandType::AttackMove;
        am.player = kAi;
        am.units = ids;
        am.target = {40, 40};
        world.issue(am);
        world.step();
        for (const auto id : ids) {
            world.registry_for_setup().get<realms::sim::Morale>(static_cast<entt::entity>(id)).value = morale;
        }
        AiParams params = test_ai_params();
        params.profiles[1].behaviors = {AiBehavior::AttackStrength};
        params.profiles[1].retreat_morale = 400;
        AiSystem ai(params, realms::sim::SupplyParams{}, {{kAi, 1}});
        std::vector<Command> out;
        ai.think(world.registry(), world.economy(), world.movement().grid(), kThinkTick, out);
        return std::ranges::any_of(out, [](const Command& c) {
            return c.type == CommandType::Move && c.target == realms::sim::TileCoord{151, 151};
        });
    };
    CHECK(retreats(300));        // low morale: home
    CHECK_FALSE(retreats(900));  // high morale and stronger: carries on
}
