// Hand-made scenarios (F3): format, round trip, a playable match and edits.

#include <algorithm>
#include <array>
#include <string>

#include <doctest/doctest.h>

#include "game/config.hpp"
#include "game/replay.hpp"
#include "game/scenario.hpp"
#include "sim/world.hpp"

using realms::game::ScenarioDoc;
using realms::sim::ScenarioPlacement;

namespace {

const realms::game::GameData& game_data() {
    static const realms::game::GameData data = [] {
        auto d = realms::game::load_game_data(REALMS_DATA_DIR);
        REQUIRE_MESSAGE(d.has_value(), (d ? std::string() : d.error()));
        return std::move(*d);
    }();
    return data;
}

// The usual generated world, as a two-player scenario.
ScenarioDoc generated_doc() {
    const realms::sim::World world(game_data().engine.world);
    return realms::game::scenario_from_world(world, "Test", 2);
}

std::size_t count(const realms::sim::ScenarioParams& s, ScenarioPlacement::Kind k) {
    return static_cast<std::size_t>(std::ranges::count(s.placements, k, &ScenarioPlacement::kind));
}

}  // namespace

TEST_CASE("Scenario: a captured world goes out to the file and comes back the same") {
    const auto& d = game_data();
    const ScenarioDoc doc = generated_doc();
    CHECK(doc.params.width == d.engine.world.map.width);
    CHECK(count(doc.params, ScenarioPlacement::Kind::Building) == 2);
    CHECK(count(doc.params, ScenarioPlacement::Kind::Unit) > 0);
    CHECK(count(doc.params, ScenarioPlacement::Kind::Node) > 100);
    const std::string text = realms::game::scenario_doc_toml(doc, d);
    const auto back = realms::game::parse_scenario_doc(text, d);
    REQUIRE_MESSAGE(back.has_value(), (back ? std::string() : back.error()));
    CHECK(back->name.base() == "Test");
    CHECK(back->params.players == 2);
    CHECK(back->params.terrain == doc.params.terrain);
    CHECK(back->params.elevation == doc.params.elevation);
    REQUIRE(back->params.placements.size() == doc.params.placements.size());
}

TEST_CASE("Scenario: it is played, with the same map and the same objects, and its replay is verified") {
    const auto& d = game_data();
    const ScenarioDoc doc = generated_doc();
    realms::game::MatchSettings settings;
    settings.rival = d.engine.ai_profile_names.front();
    settings.seed = 99;  // with a scenario, the seed does not change the map
    const auto data = realms::game::with_scenario(d, doc, settings);
    REQUIRE_MESSAGE(data.has_value(), (data ? std::string() : data.error()));
    CHECK(data->scenario_name.base() == "Test");
    realms::sim::World world(data->engine.world);
    const realms::sim::World original(d.engine.world);
    for (std::int32_t y = 0; y < world.map().height(); y += 7) {
        for (std::int32_t x = 0; x < world.map().width(); x += 7) {
            REQUIRE(world.map().terrain({x, y}) == original.map().terrain({x, y}));
        }
    }
    realms::sim::Snapshot a;
    realms::sim::Snapshot b;
    world.write_snapshot(a);
    original.write_snapshot(b);
    CHECK(a.objects.size() == b.objects.size());
    CHECK(a.entities.size() == b.entities.size());
    // It is played (the AI of player 1 decides) and the replay, with the scenario inside, is verified.
    realms::game::ReplayRecorder rec(data->files, data->engine.replay.checkpoint_interval_ticks);
    for (int t = 0; t < 400; ++t) {
        world.step();
        rec.after_step(world);
    }
    const auto replay = rec.finish(world);
    const auto replayed = realms::game::parse_game_data(replay.data);
    REQUIRE(replayed.has_value());
    CHECK(realms::game::verify_replay(replay, replayed->engine.world).ok);
}

TEST_CASE("Scenario: paint, raise, lower and erase") {
    const auto& d = game_data();
    ScenarioDoc doc = generated_doc();
    realms::sim::ScenarioParams& s = doc.params;
    const realms::sim::TileCoord c{100, 100};
    realms::game::paint_terrain(s, c, 2, 4);
    // A diamond of radius 2: 13 tiles.
    std::int32_t painted = 0;
    for (std::int32_t y = 96; y <= 104; ++y) {
        for (std::int32_t x = 96; x <= 104; ++x) {
            const bool in = std::abs(x - c.x) + std::abs(y - c.y) <= 2;
            const auto t = s.terrain[static_cast<std::size_t>(y * s.width + x)];
            painted += in && t == 4 ? 1 : 0;
        }
    }
    CHECK(painted == 13);
    const std::int32_t max_level = d.engine.world.map.elevation_levels - 1;
    realms::game::raise(s, c, 0, 100, max_level);
    CHECK(s.elevation[static_cast<std::size_t>(c.y * s.width + c.x)] == max_level);
    realms::game::raise(s, c, 0, -100, max_level);
    CHECK(s.elevation[static_cast<std::size_t>(c.y * s.width + c.x)] == 0);
    // Erase: first the unit on the tile, then the building.
    const auto building = std::ranges::find(s.placements, ScenarioPlacement::Kind::Building, &ScenarioPlacement::kind);
    REQUIRE(building != s.placements.end());
    const realms::sim::TileCoord on = building->at;
    s.placements.push_back({ScenarioPlacement::Kind::Unit, 0, 0, on});
    const auto before = s.placements.size();
    CHECK(realms::game::erase_at(s, on, d));
    CHECK(s.placements.size() == before - 1);
    CHECK(count(s, ScenarioPlacement::Kind::Building) == 2);  // the unit was gone before
    CHECK(realms::game::erase_at(s, on, d));
    CHECK(count(s, ScenarioPlacement::Kind::Building) == 1);
    // On a tile with nothing (water at the edge, no objects), nothing is erased.
    realms::sim::ScenarioParams empty = s;
    empty.placements.clear();
    CHECK_FALSE(realms::game::erase_at(empty, {0, 0}, d));
}

TEST_CASE("Scenario: clear errors in the file") {
    const auto& d = game_data();
    const std::string good = realms::game::scenario_doc_toml(generated_doc(), d);
    const auto broken = [&](std::string_view from, std::string_view to) {
        std::string t = good;
        const auto at = t.find(from);
        REQUIRE(at != std::string::npos);
        t.replace(at, from.size(), to);
        return realms::game::parse_scenario_doc(t, d);
    };
    CHECK(broken("players = 2", "players = 9").error().find("players") != std::string::npos);
    CHECK(broken("type = \"town_centre\"", "type = \"castillo\"").error().find("castillo") != std::string::npos);
    CHECK(broken("width = 256", "width = 255").error().find("tiles") != std::string::npos);
    // A letter that is not a terrain.
    std::string bad_letter = good;
    bad_letter[bad_letter.find("terrain = [\n  \"") + 15] = 'z';  // the first tile
    const auto letter = realms::game::parse_scenario_doc(bad_letter, d);
    REQUIRE_FALSE(letter.has_value());
    CHECK(letter.error().find("terrain") != std::string::npos);
}

TEST_CASE("Scenario: the mirrored map is the same seen from both players") {
    const auto& d = game_data();
    const ScenarioDoc doc = realms::game::mirrored_scenario(generated_doc(), d);
    const auto& s = doc.params;
    REQUIRE(s.width == s.height);
    const std::int32_t n = s.width;
    for (std::int32_t y = 0; y < n; y += 3) {
        for (std::int32_t x = 0; x < n; x += 3) {
            const auto a = static_cast<std::size_t>(y * n + x);
            const auto b = static_cast<std::size_t>((n - 1 - y) * n + (n - 1 - x));
            REQUIRE(s.terrain[a] == s.terrain[b]);
            REQUIRE(s.elevation[a] == s.elevation[b]);
        }
    }
    realms::sim::WorldParams p = d.engine.world;
    p.scenario = s;
    const realms::sim::World world(p);
    realms::sim::Snapshot snap;
    world.write_snapshot(snap);
    std::array<std::size_t, 2> units{};
    std::array<std::size_t, 2> buildings{};
    std::size_t nodes = 0;
    for (const auto& e : snap.entities) {
        ++units.at(e.owner);
    }
    for (const auto& o : snap.objects) {
        if (o.kind == realms::sim::ObjectKind::Building) {
            ++buildings.at(o.owner);
        } else {
            ++nodes;
        }
    }
    CHECK(units[0] > 0);
    CHECK(units[0] == units[1]);
    CHECK(buildings[0] == 1);
    CHECK(buildings[1] == 1);
    CHECK(nodes % 2 == 0);  // each resource and its mirror
    CHECK(world.player_state(0).stock == world.player_state(1).stock);
}

TEST_CASE("Mirror map: both players start the same and the replay plays back") {
    realms::game::MatchSettings settings;
    settings.seed = 5;
    settings.rival = game_data().engine.ai_profile_names.front();
    settings.map = "Mirror";
    const auto data = realms::game::with_match_settings(game_data(), settings);
    REQUIRE_MESSAGE(data.has_value(), (data ? std::string() : data.error()));
    REQUIRE(data->engine.world.scenario.active());
    realms::sim::World world(data->engine.world);
    const realms::sim::TileMap& map = world.map();
    const std::int32_t n = map.width();
    for (std::int32_t y = 0; y < n; y += 5) {
        for (std::int32_t x = 0; x < n; x += 5) {
            REQUIRE(map.terrain({x, y}) == map.terrain({n - 1 - x, n - 1 - y}));
        }
    }
    realms::game::ReplayRecorder rec(data->files, data->engine.replay.checkpoint_interval_ticks);
    for (int t = 0; t < 300; ++t) {
        world.step();
        rec.after_step(world);
    }
    const auto replay = rec.finish(world);
    const auto replayed = realms::game::parse_game_data(replay.data);
    REQUIRE(replayed.has_value());
    CHECK(realms::game::verify_replay(replay, replayed->engine.world).ok);
}

TEST_CASE("Fords: units cross over them but nothing is built on them") {
    const auto& d = game_data();
    const auto doc = realms::game::parse_scenario_doc(R"(
players = 2
width = 20
height = 20
base = "grassland"

[[paint]]
at = [10, 0]
to = [[10, 19]]
radius = 1
terrain = "ford"
)",
                                                   d);
    REQUIRE(doc.has_value());
    realms::sim::WorldParams p = d.engine.world;
    p.scenario = doc->params;
    p.ai_players.clear();
    const realms::sim::World world(p);
    const auto casa = std::ranges::find(d.buildings.types, std::string("house"), &realms::game::BuildingInfo::name);
    REQUIRE(casa != d.buildings.types.end());
    const auto type = static_cast<realms::sim::BuildingTypeId>(casa - d.buildings.types.begin());
    CHECK(world.can_place(type, {3, 5}));
    CHECK_FALSE(world.can_place(type, {9, 5}));   // it stands on the ford
    CHECK_FALSE(world.can_place(type, {11, 5}));  // too
    CHECK(world.movement().grid().passable({10, 5}));
}
