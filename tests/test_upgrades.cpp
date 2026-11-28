// Blacksmith tests (C1): researching costs and takes time; it requires the previous upgrade; it
// is not repeated nor researched twice at once; cancelling it returns the cost; what is
// researched counts for the units that were already there and for the new ones, in attack and in
// armour, and only for the classes it names.

#include <cstdint>
#include <vector>

#include <doctest/doctest.h>

#include "sim/world.hpp"
#include "test_helpers.hpp"

using realms::sim::Command;
using realms::sim::CommandType;
using realms::sim::UpgradeType;
using realms::sim::World;
using realms::sim::WorldParams;
using namespace realms::test;

namespace {

constexpr realms::sim::UpgradeId kSharp = 0;   // +1 melee to the infantry
constexpr realms::sim::UpgradeId kSteel = 1;   // +1 more, requires the previous one
constexpr realms::sim::UpgradeId kArmor = 2;   // +1/+1 armour to the infantry
constexpr std::int32_t kTicks = 50;

WorldParams forge_params() {
    WorldParams p = test_world_params(0, 16);
    p.map.bands = {{realms::sim::kElevationRange, 1}};
    p.demo.player = 1;
    UpgradeType u;
    u.at = kBarracks;  // in the test, the barracks play the blacksmith
    u.cost = stock(0, 0, 0, 50);
    u.research_ticks = kTicks;
    u.classes = 1U << kClassInfantry;
    u.attack_melee = 1;
    p.upgrades.push_back(u);
    u.requires_upgrade = kSharp;
    p.upgrades.push_back(u);
    u.requires_upgrade.reset();
    u.attack_melee = 0;
    u.armor_melee = 1;
    u.armor_pierce = 1;
    p.upgrades.push_back(u);
    return p;
}

Command research(std::uint32_t forge, realms::sim::UpgradeId u, realms::sim::PlayerId player = 0) {
    Command c;
    c.type = CommandType::Research;
    c.player = player;
    c.object = forge;
    c.kind = u;
    return c;
}

std::int32_t gold(const World& w, realms::sim::PlayerId p = 0) {
    return w.player_state(p).stock[realms::sim::resource_index(realms::sim::Resource::Gold)];
}

void run(World& w, int ticks) {
    for (int t = 0; t < ticks; ++t) {
        w.step();
    }
}

}  // namespace

TEST_CASE("Blacksmith: researching costs, takes time and requires the previous upgrade") {
    World w(forge_params());
    const auto forge = *w.spawn_building(0, kBarracks, {40, 40}, true);
    w.set_stock(0, stock(0, 0, 0, 200));
    w.issue(research(forge, kSteel));  // without the previous one: no
    w.step();
    CHECK(gold(w) == 200);
    w.issue(research(forge, kSharp));
    w.step();
    CHECK(gold(w) == 150);
    w.issue(research(forge, kArmor));  // busy: one at a time
    w.step();
    CHECK(gold(w) == 150);
    run(w, kTicks);
    CHECK(w.economy().researched(0, kSharp));
    w.issue(research(forge, kSharp));  // already done
    w.step();
    CHECK(gold(w) == 150);
    w.issue(research(forge, kSteel));  // now yes
    w.step();
    CHECK(gold(w) == 100);
}

TEST_CASE("Blacksmith: cancelling the research returns the cost") {
    World w(forge_params());
    const auto forge = *w.spawn_building(0, kBarracks, {40, 40}, true);
    w.set_stock(0, stock(0, 0, 0, 100));
    w.issue(research(forge, kArmor));
    run(w, 10);
    CHECK(gold(w) == 50);
    Command cancel;
    cancel.type = CommandType::CancelTrain;
    cancel.player = 0;
    cancel.object = forge;
    w.issue(cancel);
    run(w, kTicks + 5);
    CHECK(gold(w) == 100);
    CHECK_FALSE(w.economy().researched(0, kArmor));
}

TEST_CASE("Blacksmith: what is researched counts for the units already there and for the new ones") {
    World w(forge_params());
    const auto forge = *w.spawn_building(0, kBarracks, {40, 40}, true);
    w.set_stock(0, stock(0, 0, 0, 200));
    const auto old_soldier = w.spawn_unit(0, kSoldier, {30, 30});
    const auto enemy = w.spawn_unit(1, kSoldier, {60, 60});
    w.step();
    const auto& cb = w.combat();
    const auto e_enemy = static_cast<entt::entity>(enemy);
    const auto e_old = static_cast<entt::entity>(old_soldier);
    const std::int32_t before = cb.damage(kSoldier, 0, 100, w.registry(), e_enemy);
    const std::int32_t taken_before = cb.damage(kSoldier, 1, 100, w.registry(), e_old);
    const std::int32_t archer_before = cb.damage(kArcher, 0, 100, w.registry(), e_enemy);
    w.issue(research(forge, kSharp));
    run(w, kTicks + 2);
    w.issue(research(forge, kArmor));
    run(w, kTicks + 2);
    REQUIRE(w.economy().researched(0, kSharp));
    REQUIRE(w.economy().researched(0, kArmor));
    // Attack: +1 to the soldier (type and owner: the one already there and the one to come).
    CHECK(cb.damage(kSoldier, 0, 100, w.registry(), e_enemy) == before + 1);
    // The archer (another class) gains nothing.
    CHECK(cb.damage(kArcher, 0, 100, w.registry(), e_enemy) == archer_before);
    // Armour: the soldier already there takes 1 less; and a new one, too.
    CHECK(cb.damage(kSoldier, 1, 100, w.registry(), e_old) == taken_before - 1);
    const auto fresh = w.spawn_unit(0, kSoldier, {32, 30});
    CHECK(cb.damage(kSoldier, 1, 100, w.registry(), static_cast<entt::entity>(fresh)) == taken_before - 1);
    // The rival's do not change.
    CHECK(cb.damage(kSoldier, 1, 100, w.registry(), e_enemy) == before);
}
