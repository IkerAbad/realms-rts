// Random order tests (G2): real matches with random orders, valid and
// malformed, without breaking, without leaving the invariants and without ceasing to be
// deterministic (two worlds side by side and the recorded replay). Here, short matches;
// realms_fuzz makes them long in the CI.

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include <doctest/doctest.h>

#include "game/campaign.hpp"
#include "game/config.hpp"
#include "game/fuzz.hpp"
#include "game/scenario.hpp"

namespace {

const realms::game::GameData& game_data() {
    static const realms::game::GameData data = [] {
        auto d = realms::game::load_game_data(REALMS_DATA_DIR);
        REQUIRE_MESSAGE(d.has_value(), (d ? std::string() : d.error()));
        return std::move(*d);
    }();
    return data;
}

void run(const realms::game::GameData& data, std::uint64_t seed, std::int32_t ticks) {
    realms::game::FuzzParams params;
    params.orders_per_tick = 2;
    const auto r = realms::game::run_fuzz(data, seed, ticks, params, 50);
    CAPTURE(seed);
    CHECK_MESSAGE(!r.failure, r.failure.value_or(""));
    CHECK(r.orders == 2 * ticks);
}

}  // namespace

TEST_CASE("Random orders: a normal match with fog and four players") {
    realms::game::MatchSettings s;
    s.seed = 7;
    s.fog = true;
    s.rival = game_data().engine.ai_profile_names.back();
    s.seats = {"human", "ai", "human", "ai"};
    const auto data = realms::game::with_match_settings(game_data(), s);
    REQUIRE(data.has_value());
    for (const std::uint64_t seed : {1U}) {
        run(*data, seed, 300);
    }
}

TEST_CASE("Random orders: a chapter with walls, towers and camps") {
    std::vector<std::string> errors;
    const auto campaigns = realms::game::load_campaigns(REALMS_DATA_DIR, errors);
    const auto navas = std::ranges::find(campaigns, std::string("navas"), &realms::game::Campaign::id);
    REQUIRE(navas != campaigns.end());
    const auto& c = *navas;
    const auto ch = std::ranges::find(c.chapters, "calatrava", &realms::game::CampaignChapter::id);
    REQUIRE(ch != c.chapters.end());
    std::ifstream in(c.dir / ch->scenario, std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    const auto doc = realms::game::parse_scenario_doc(text, game_data());
    REQUIRE(doc.has_value());
    realms::game::MatchSettings s;
    s.rival = ch->rival;
    const auto data = realms::game::with_scenario(game_data(), *doc, s);
    REQUIRE(data.has_value());
    run(*data, 3, 300);
}

TEST_CASE("Random orders: the invariants detect what is wrong") {
    const auto& d = game_data();
    realms::sim::World world(d.engine.world);
    CHECK_FALSE(realms::game::check_invariants(world));
    realms::sim::Stock negative{};
    negative[0] = -1;
    world.set_stock(0, negative);
    const auto bad = realms::game::check_invariants(world);
    REQUIRE(bad);
    CHECK(bad->find("negative") != std::string::npos);
}

// Found by realms_fuzz: an order with a repeated unit (it can arrive over the network)
// garrisoned the same unit twice and the simulation aborted.
TEST_CASE("Random orders: a unit repeated in an order counts only once") {
    const auto doc = realms::game::parse_scenario_doc(R"(
players = 2
width = 24
height = 24
base = "grassland"

[[building]]
player = 0
type = "wooden_tower"
at = [10, 10]

[[unit]]
player = 0
type = "levy"
at = [6, 10]
count = 2
)",
                                                   game_data());
    REQUIRE(doc.has_value());
    realms::sim::WorldParams p = game_data().engine.world;
    p.scenario = doc->params;
    p.ai_players.clear();
    realms::sim::World world(p);
    realms::sim::Snapshot s;
    world.write_snapshot(s);
    REQUIRE(s.entities.size() == 2);
    const auto tower =
        std::ranges::find(s.objects, realms::sim::ObjectKind::Building, &realms::sim::SnapshotObject::kind);
    REQUIRE(tower != s.objects.end());
    const std::uint32_t tower_id = tower->id;  // the snapshot is rewritten below
    realms::sim::Command c;
    c.type = realms::sim::CommandType::Garrison;
    c.player = 0;
    c.units = {s.entities[0].id, s.entities[0].id, s.entities[1].id, s.entities[0].id};
    c.object = tower_id;
    world.issue(c);
    for (int t = 0; t < 400; ++t) {
        world.step();
    }
    world.write_snapshot(s);
    const auto t = std::ranges::find(s.objects, tower_id, &realms::sim::SnapshotObject::id);
    REQUIRE(t != s.objects.end());
    CHECK(t->garrison == 2);
    CHECK_FALSE(realms::game::check_invariants(world));
}
