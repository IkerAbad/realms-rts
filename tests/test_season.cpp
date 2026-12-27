// The campaign season (H2): which season it is at each tick and what each one changes
// (march, farm harvest, forest forage and consumption of provisions), with
// summer at 100 % in everything; and the season of data/, of the scenario and of the menu.

#include <cstdint>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "game/config.hpp"
#include "game/scenario.hpp"
#include "sim/season.hpp"
#include "sim/world.hpp"
#include "test_helpers.hpp"

using realms::sim::Command;
using realms::sim::CommandType;
using realms::sim::SeasonParams;
using realms::sim::World;
using realms::sim::WorldParams;
using namespace realms::test;

namespace {

constexpr std::uint8_t kSpring = 0;
constexpr std::uint8_t kSummer = 1;
constexpr std::uint8_t kAutumn = 2;
constexpr std::uint8_t kWinter = 3;

// The figures of data/config/engine.toml.
SeasonParams seasons(std::uint8_t start) {
    SeasonParams s;
    s.seasons[kSpring] = {50, 75, 90, 100};
    s.seasons[kSummer] = {100, 100, 100, 100};
    s.seasons[kAutumn] = {125, 125, 90, 100};
    s.seasons[kWinter] = {0, 25, 75, 125};
    s.start = start;
    return s;
}

WorldParams world_in(std::uint8_t season) {
    WorldParams p = test_world_params(0, 16);
    p.map.bands = {{realms::sim::kElevationRange, 1}};
    p.season = seasons(season);
    return p;
}

Command order(CommandType type, std::vector<std::uint32_t> units, std::uint32_t object = realms::sim::kNoObject,
              realms::sim::TileCoord target = {}) {
    Command c;
    c.type = type;
    c.player = 0;
    c.units = std::move(units);
    c.object = object;
    c.target = target;
    return c;
}

void run(World& w, std::int32_t ticks) {
    for (std::int32_t t = 0; t < ticks; ++t) {
        w.step();
    }
}

const realms::game::GameData& game_data() {
    static const realms::game::GameData data = [] {
        auto d = realms::game::load_game_data(REALMS_DATA_DIR);
        REQUIRE_MESSAGE(d.has_value(), (d ? std::string() : d.error()));
        return std::move(*d);
    }();
    return data;
}

}  // namespace

TEST_CASE("Season: fixed by default; with season_ticks, spring, summer, autumn, winter and round again") {
    SeasonParams s = seasons(kSummer);
    CHECK(realms::sim::season_at(s, 0) == kSummer);
    CHECK(realms::sim::season_at(s, 1'000'000) == kSummer);  // season_ticks = 0: it does not change
    s.start = kAutumn;
    s.season_ticks = 100;
    CHECK(realms::sim::season_at(s, 0) == kAutumn);
    CHECK(realms::sim::season_at(s, 99) == kAutumn);
    CHECK(realms::sim::season_at(s, 100) == kWinter);
    CHECK(realms::sim::season_at(s, 200) == kSpring);
    CHECK(realms::sim::season_at(s, 300) == kSummer);
    CHECK(realms::sim::season_at(s, 400) == kAutumn);
    CHECK(realms::sim::season_effects(s, 150).march_percent == 75);
}

TEST_CASE("Season: in winter units march at 75 % of their summer pace") {
    const auto marched = [](std::uint8_t season) {
        World world(world_in(season));
        const auto soldier = world.spawn_unit(0, kSoldier, {100, 100});
        world.issue(order(CommandType::Move, {soldier}, realms::sim::kNoObject, {140, 100}));
        run(world, 100);
        CHECK(world.season() == season);
        realms::sim::Snapshot s;
        world.write_snapshot(s);
        CHECK(s.season == season);
        return (s.entities.front().pos.x - realms::sim::Fixed::from_int(100)).raw();
    };
    const std::int64_t summer = marched(kSummer);
    const std::int64_t winter = marched(kWinter);
    REQUIRE(summer > 0);
    // 75 %, with a 2 % margin for starting and arriving.
    CHECK(winter * 100 >= summer * 73);
    CHECK(winter * 100 <= summer * 77);
}

TEST_CASE("Season: the farm gives nothing in winter, half in spring and more in autumn") {
    const auto harvested = [](std::uint8_t season) {
        WorldParams p = world_in(season);
        p.unit_types[kVillager].carry_capacity = 1000;  // it is not going to unload: the rate is measured
        World world(p);
        const auto farm = world.spawn_building(0, kFarm, {100, 100}, true);
        REQUIRE(farm.has_value());
        const auto villager = world.spawn_unit(0, kVillager, {98, 98});
        world.issue(order(CommandType::Gather, {villager}, *farm));
        run(world, 1000);
        realms::sim::Snapshot s;
        world.write_snapshot(s);
        return s.entities.front().carried;
    };
    const std::int32_t summer = harvested(kSummer);
    REQUIRE(summer > 20);
    CHECK(harvested(kWinter) == 0);
    const std::int32_t spring = harvested(kSpring);
    CHECK(spring * 2 >= summer - 2);
    CHECK(spring * 2 <= summer + 2);
    CHECK(harvested(kAutumn) > summer);
}

TEST_CASE("Season: natural resources are gathered the same in any season") {
    const auto gathered = [](std::uint8_t season) {
        WorldParams p = world_in(season);
        p.unit_types[kVillager].carry_capacity = 1000;
        World world(p);
        const auto mine = *world.spawn_node(kGoldMine, {102, 100});
        const auto villager = world.spawn_unit(0, kVillager, {100, 100});
        world.issue(order(CommandType::Gather, {villager}, mine));
        run(world, 1000);
        realms::sim::Snapshot s;
        world.write_snapshot(s);
        return s.entities.front().carried;
    };
    CHECK(gathered(kWinter) == gathered(kSummer));
}

TEST_CASE("Season: in the cold more is eaten and the forest gives less forage") {
    // A soldier without a source of its own, next to the forest: it uses up rations and forages.
    const auto camp = [](std::uint8_t season, std::int32_t& foraged) {
        WorldParams p = world_in(season);
        p.demo.player = 1;
        for (auto& u : p.unit_types) {
            u.supply.rations = 100;
            u.supply.ration_ticks = 10;
        }
        p.supply.forage = true;
        p.supply.forage_reach_tiles = 2;
        p.supply.forest_forage_ticks = 20;
        p.supply.resupply_interval_ticks = 1;
        p.supply.ration_cost = stock(1, 0, 0, 0);
        World world(p);
        REQUIRE(world.spawn_node(kTree, {101, 100}).has_value());
        const auto soldier = world.spawn_unit(0, kSoldier, {100, 100});
        foraged = 0;
        for (int t = 0; t < 800; ++t) {
            world.step();
            foraged += world.supply().last_stats().foraged;
        }
        return world.registry().get<realms::sim::Supply>(static_cast<entt::entity>(soldier)).rations;
    };
    std::int32_t summer_forage = 0;
    std::int32_t winter_forage = 0;
    const std::int32_t summer = camp(kSummer, summer_forage);
    const std::int32_t winter = camp(kWinter, winter_forage);
    MESSAGE("summer: ", summer, " rations, ", summer_forage, " from the forest; winter: ", winter, " rations, ",
            winter_forage, " from the forest");
    // One ration every 20 ticks of forest in summer and every 80 in winter (25 %).
    CHECK(summer_forage >= 36);
    CHECK(winter_forage * 4 >= summer_forage - 4);
    CHECK(winter_forage * 4 <= summer_forage + 4);
    // 800 ticks: in summer 80 rations are eaten (one every 10 ticks); in winter, 100
    // (one every 8). What remains is what there was, minus what was eaten, plus what was foraged.
    CHECK(summer == 100 - 80 + summer_forage);
    CHECK(winter == 100 - 100 + winter_forage);
}

TEST_CASE("Season: data/ brings all four, starts in summer and the menu or the scenario chooses it") {
    const auto& d = game_data();
    REQUIRE(d.engine.season_names == std::vector<std::string>{"spring", "summer", "autumn", "winter"});
    const SeasonParams& s = d.engine.world.season;
    CHECK(s.start == kSummer);
    CHECK(s.season_ticks == 0);
    const auto& summer = s.seasons[kSummer];
    CHECK((summer.farm_percent == 100 && summer.forage_percent == 100 && summer.march_percent == 100 &&
           summer.ration_percent == 100));
    CHECK(s.seasons[kWinter].farm_percent == 0);

    realms::game::MatchSettings settings;
    settings.rival = "normal";
    settings.season = "autumn";
    const auto autumn = realms::game::with_match_settings(d, settings);
    REQUIRE_MESSAGE(autumn.has_value(), (autumn ? std::string() : autumn.error()));
    CHECK(autumn->engine.world.season.start == kAutumn);

    const std::string scenario = R"(
name = "Winter"
players = 2
width = 32
height = 32
base = "grassland"
season = "winter"

[[building]]
player = 0
type = "house"
at = [3, 3]

[[building]]
player = 1
type = "house"
at = [26, 26]
)";
    const auto doc = realms::game::parse_scenario_doc(scenario, d);
    REQUIRE_MESSAGE(doc.has_value(), (doc ? std::string() : doc.error()));
    CHECK(doc->season == "winter");
    // The scenario's one overrides the menu's, and it goes out and comes back through the format.
    const auto winter = realms::game::with_scenario(d, *doc, settings);
    REQUIRE_MESSAGE(winter.has_value(), (winter ? std::string() : winter.error()));
    CHECK(winter->engine.world.season.start == kWinter);
    CHECK(realms::game::scenario_doc_toml(*doc, d).find("season = \"winter\"") != std::string::npos);

    // A season that does not exist: a clear error, in the scenario and in the menu.
    std::string bad = scenario;
    bad.replace(bad.find("winter"), 6, "monsoon");
    const auto wrong = realms::game::parse_scenario_doc(bad, d);
    REQUIRE_FALSE(wrong.has_value());
    CHECK(wrong.error().find("monsoon") != std::string::npos);
    settings.season = "monsoon";
    const auto wrong_menu = realms::game::with_match_settings(d, settings);
    REQUIRE_FALSE(wrong_menu.has_value());
    CHECK(wrong_menu.error().find("monsoon") != std::string::npos);
}
