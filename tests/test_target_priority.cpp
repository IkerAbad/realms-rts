// Target priority: a unit that picks its target on its own deals first with whoever
// attacks it, then with the armed, the siege, the baggage train and the villagers; within each class,
// with the nearest. The same rule for the player and for the AI.

#include <cstdint>
#include <vector>

#include <doctest/doctest.h>

#include "sim/world.hpp"
#include "test_helpers.hpp"

using realms::sim::Combatant;
using realms::sim::TargetClass;
using realms::sim::World;
using realms::sim::WorldParams;
using namespace realms::test;

namespace {

WorldParams priority_world() {
    WorldParams p = test_world_params(0, 16);
    p.map.bands = {{realms::sim::kElevationRange, 1}};
    p.demo.player = 1;
    p.combat.target_priority = {TargetClass::AttackingMe, TargetClass::Armed, TargetClass::Siege,
                                TargetClass::Carrier, TargetClass::Worker, TargetClass::Other};
    return p;
}

entt::entity target_of(const World& w, std::uint32_t id) {
    return w.registry().get<Combatant>(static_cast<entt::entity>(id)).target;
}

void run(World& w, std::int32_t ticks) {
    for (std::int32_t t = 0; t < ticks; ++t) {
        w.step();
    }
}

}  // namespace

TEST_CASE("Priority: the armed before the nearest villager") {
    World world(priority_world());
    const auto me = world.spawn_unit(0, kSoldier, {100, 100});
    world.spawn_unit(1, kVillager, {101, 100});              // right next to it
    const auto soldier = world.spawn_unit(1, kSoldier, {104, 100});  // further away, armed
    // The armed come first; if the enemy soldier also picks me, all the more so.
    run(world, 12);
    CHECK(target_of(world, me) == static_cast<entt::entity>(soldier));
}

TEST_CASE("Priority: without a list, the nearest (previous behaviour)") {
    WorldParams p = priority_world();
    p.combat.target_priority.clear();
    World world(p);
    const auto me = world.spawn_unit(0, kSoldier, {100, 100});
    const auto villager = world.spawn_unit(1, kVillager, {101, 100});
    world.spawn_unit(1, kSoldier, {104, 100});
    run(world, 12);
    CHECK(target_of(world, me) == static_cast<entt::entity>(villager));
}

TEST_CASE("Priority: whoever attacks me before another armed one nearer") {
    WorldParams p = priority_world();
    // Long-range enemy archer that has me as its target; an enemy soldier closer
    // that does not attack me (it holds position and its sight does not reach me).
    World world(p);
    const auto me = world.spawn_unit(0, kSoldier, {100, 100});
    const auto near = world.spawn_unit(1, kSoldier, {103, 100});
    const auto archer = world.spawn_unit(1, kArcher, {105, 101});
    realms::sim::Command hold;
    hold.type = realms::sim::CommandType::SetStance;
    hold.player = 1;
    hold.kind = static_cast<std::uint8_t>(realms::sim::Stance::HoldGround);
    hold.units = {near, archer};
    world.issue(hold);
    realms::sim::Command shoot;
    shoot.type = realms::sim::CommandType::Attack;
    shoot.player = 1;
    shoot.units = {archer};
    shoot.object = me;
    world.issue(shoot);
    // My soldier, standing still, not searching yet (its first search comes in a few ticks).
    run(world, 12);
    REQUIRE(target_of(world, archer) == static_cast<entt::entity>(me));
    CHECK(target_of(world, me) == static_cast<entt::entity>(archer));
}
