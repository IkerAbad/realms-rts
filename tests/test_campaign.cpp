// Objetivos de escenario y campaña (F4): cada objetivo, quién gana y quién pierde, el
// formato y los capítulos de data/campaigns (se cargan, todo cabe, se juegan igual).

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <string>

#include <doctest/doctest.h>

#include "game/campaign.hpp"
#include "game/config.hpp"
#include "game/i18n.hpp"
#include "game/scenario.hpp"
#include "sim/world.hpp"

using realms::game::ScenarioDoc;
using realms::sim::Command;
using realms::sim::CommandType;
using realms::sim::ObjectiveStatus;

namespace {

const realms::game::GameData& game_data() {
    static const realms::game::GameData data = [] {
        auto d = realms::game::load_game_data(REALMS_DATA_DIR);
        REQUIRE_MESSAGE(d.has_value(), (d ? std::string() : d.error()));
        return std::move(*d);
    }();
    return data;
}

ScenarioDoc parse(const std::string& text) {
    auto doc = realms::game::parse_scenario_doc(text, game_data());
    REQUIRE_MESSAGE(doc.has_value(), (doc ? std::string() : doc.error()));
    return std::move(*doc);
}

// Prado de 32 x 32 con dos jugadores: un edificio de cada uno lejos del otro y lo que
// añada `extra` (objetos y objetivos). Sin IA: solo cambia lo que ordena la prueba.
realms::sim::WorldParams small_world(const std::string& extra) {
    const std::string text = std::format(R"(
name = "Prueba"
players = 2
width = 32
height = 32
base = "grassland"

[[building]]
player = 0
type = "house"
at = [3, 3]

[[building]]
player = 1
type = "house"
at = [26, 26]
{})",
                                         extra);
    realms::sim::WorldParams p = game_data().engine.world;
    p.scenario = parse(text).params;
    p.ai_players.clear();
    return p;
}

std::vector<std::uint32_t> units_of(const realms::sim::World& world, realms::sim::PlayerId player) {
    realms::sim::Snapshot s;
    world.write_snapshot(s);
    std::vector<std::uint32_t> out;
    for (const auto& e : s.entities) {
        if (e.owner == player) {
            out.push_back(e.id);
        }
    }
    return out;
}

std::uint32_t building_of(const realms::sim::World& world, realms::sim::PlayerId player) {
    realms::sim::Snapshot s;
    world.write_snapshot(s);
    for (const auto& o : s.objects) {
        if (o.kind == realms::sim::ObjectKind::Building && o.owner == player) {
            return o.id;
        }
    }
    FAIL("sin edificio");
    return 0;
}

Command order(CommandType type, realms::sim::PlayerId player, std::vector<std::uint32_t> units,
              std::uint32_t object = realms::sim::kNoObject, realms::sim::TileCoord target = {}) {
    Command c;
    c.type = type;
    c.player = player;
    c.units = std::move(units);
    c.object = object;
    c.target = target;
    return c;
}

// Avanza hasta que haya ganador o pasen max_ticks.
void run_until_decided(realms::sim::World& world, int max_ticks) {
    for (int t = 0; t < max_ticks && !world.objectives().winner(); ++t) {
        world.step();
    }
}

std::string read_file(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

constexpr std::string_view kKnights = R"(
[[unit]]
player = {}
type = "knight"
at = [{}, {}]
count = 6
cols = 3
)";

}  // namespace

TEST_CASE("Objetivos: sin objetivos no hay ganador ni cambia nada") {
    realms::sim::World world(small_world(""));
    CHECK_FALSE(world.objectives().active());
    for (int t = 0; t < 40; ++t) {
        world.step();
    }
    CHECK_FALSE(world.objectives().winner());
    CHECK_FALSE(world.objectives().lost(0));
}

TEST_CASE("Objetivos: sobrevivir gana al cumplirse el plazo y el otro pierde") {
    realms::sim::World world(small_world(R"(
[[objective]]
player = 1
kind = "survive"
seconds = 2

[[objective]]
player = 0
kind = "destroy"
target = 1
)"));
    run_until_decided(world, 30);
    CHECK_FALSE(world.objectives().winner());
    run_until_decided(world, 200);
    REQUIRE(world.objectives().winner());
    CHECK(*world.objectives().winner() == 1);
    CHECK(world.objectives().lost(0));
    CHECK_FALSE(world.objectives().lost(1));
    CHECK(world.tick() <= 2 * realms::sim::kTicksPerSecond + 20);  // se comprueba cada 10 ticks
}

TEST_CASE("Objetivos: destruir el edificio del rival da la victoria") {
    realms::sim::World world(small_world(std::format(kKnights, 0, 20, 20) + R"(
[[objective]]
player = 0
kind = "destroy"
text = "Derriba la casa"
target = 1
building = "house"
)"));
    world.issue(order(CommandType::Attack, 0, units_of(world, 0), building_of(world, 1)));
    run_until_decided(world, 6000);
    REQUIRE(world.objectives().winner());
    CHECK(*world.objectives().winner() == 0);
    CHECK(world.objectives().status()[0] == ObjectiveStatus::Done);
    realms::sim::Snapshot s;
    world.write_snapshot(s);
    CHECK(s.winner == 0);
    REQUIRE(s.objectives.size() == 1);
    CHECK(s.objectives[0] == ObjectiveStatus::Done);
}

TEST_CASE("Objetivos: perder lo que hay que conservar es la derrota") {
    realms::sim::World world(small_world(std::format(kKnights, 1, 8, 8) + R"(
[[objective]]
player = 0
kind = "keep"
building = "house"

[[objective]]
player = 0
kind = "survive"
seconds = 3600
)"));
    world.issue(order(CommandType::Attack, 1, units_of(world, 1), building_of(world, 0)));
    for (int t = 0; t < 6000 && !world.objectives().lost(0); ++t) {
        world.step();
    }
    CHECK(world.objectives().lost(0));
    CHECK(world.objectives().status()[0] == ObjectiveStatus::Failed);
    CHECK_FALSE(world.objectives().winner());  // el otro no tiene objetivos que cumplir
}

TEST_CASE("Objetivos: llegar a la zona con bastantes tropas") {
    realms::sim::World world(small_world(std::format(kKnights, 0, 4, 10) + R"(
[[unit]]
player = 0
type = "villager"
at = [4, 14]
count = 6

[[objective]]
player = 0
kind = "reach"
count = 6
zone = [16, 1, 30, 14]
)"));
    // Los aldeanos no son tropa: llegar con ellos no cuenta.
    std::vector<std::uint32_t> villagers;
    std::vector<std::uint32_t> knights;
    realms::sim::Snapshot s;
    world.write_snapshot(s);
    for (const auto& e : s.entities) {
        (game_data().units.types[e.type].name == "villager" ? villagers : knights).push_back(e.id);
    }
    world.issue(order(CommandType::Move, 0, villagers, realms::sim::kNoObject, {23, 7}));
    run_until_decided(world, 1200);
    CHECK_FALSE(world.objectives().winner());
    world.issue(order(CommandType::Move, 0, knights, realms::sim::kNoObject, {23, 7}));
    run_until_decided(world, 1200);
    REQUIRE(world.objectives().winner());
    CHECK(*world.objectives().winner() == 0);
}

TEST_CASE("Objetivos: reunir recursos y derrotar al rival") {
    SUBCASE("assemble") {
        realms::sim::World world(small_world(R"(
[[player]]
stock = { food = 500 }

[[objective]]
player = 0
kind = "assemble"
resource = "food"
count = 400
)"));
        run_until_decided(world, 20);
        REQUIRE(world.objectives().winner());
        CHECK(*world.objectives().winner() == 0);
    }
    SUBCASE("recoger: cuenta lo recogido, no lo que hay en el almacén") {
        realms::sim::World world(small_world(R"(
[[building]]
player = 0
type = "mill"
at = [8, 3]

[[node]]
type = "berry_bush"
at = [12, 4]

[[unit]]
player = 0
type = "villager"
at = [10, 6]
count = 3

[[player]]
stock = { food = 500 }

[[objective]]
player = 0
kind = "gather"
resource = "food"
count = 20
)"));
        world.step();
        CHECK(world.objectives().status()[0] == ObjectiveStatus::Pending);  // 500 guardados, 0 recogidos
        realms::sim::Snapshot s;
        world.write_snapshot(s);
        const auto bush = std::ranges::find(s.objects, realms::sim::ObjectKind::Resource,
                                             &realms::sim::SnapshotObject::kind);
        REQUIRE(bush != s.objects.end());
        world.issue(order(CommandType::Gather, 0, units_of(world, 0), bush->id));
        run_until_decided(world, 6000);
        REQUIRE(world.objectives().winner());
        CHECK(world.player_state(0).stats.gathered[0] >= 20);
    }
    SUBCASE("defeat") {
        realms::sim::World world(small_world(std::format(kKnights, 0, 20, 20) + R"(
[[objective]]
player = 0
kind = "defeat"
target = 1
)"));
        world.issue(order(CommandType::Attack, 0, units_of(world, 0), building_of(world, 1)));
        run_until_decided(world, 6000);
        REQUIRE(world.objectives().winner());
        CHECK(world.player_state(1).defeated);
    }
}

TEST_CASE("Objetivos: tener cuenta los edificios terminados y las unidades del tipo") {
    const auto& d = game_data();
    realms::sim::World world(small_world(R"(
[[unit]]
player = 0
type = "villager"
at = [8, 8]
count = 3

[[player]]
stock = { wood = 200 }

[[objective]]
player = 0
kind = "have"
building = "house"
count = 2

[[objective]]
player = 0
kind = "have"
unit = "villager"
count = 3

[[objective]]
player = 0
kind = "have"
unit = "*"
)"));
    const auto status = [&](std::size_t i) { return world.objectives().status()[i]; };
    world.step();
    CHECK(status(1) == ObjectiveStatus::Done);     // tres aldeanos
    CHECK(status(2) == ObjectiveStatus::Pending);  // "*" es tropa: los aldeanos no cuentan
    CHECK(status(0) == ObjectiveStatus::Pending);  // una casa de dos

    // Una casa en obra no cuenta; terminada, sí.
    const auto casa = d.buildings.find("house");
    REQUIRE(casa.has_value());
    Command place;
    place.type = CommandType::Place;
    place.player = 0;
    place.units = units_of(world, 0);
    place.kind = static_cast<std::uint8_t>(*casa);
    place.target = {12, 12};
    world.issue(place);
    for (int t = 0; t < 100; ++t) {
        world.step();
    }
    realms::sim::Snapshot s;
    world.write_snapshot(s);
    const auto houses = std::ranges::count_if(s.objects, [](const realms::sim::SnapshotObject& o) {
        return o.kind == realms::sim::ObjectKind::Building && o.owner == 0;
    });
    REQUIRE(houses == 2);  // la nueva ya está puesta, en obra
    CHECK(status(0) == ObjectiveStatus::Pending);
    for (int t = 0; t < 6000 && status(0) == ObjectiveStatus::Pending; ++t) {
        world.step();
    }
    CHECK(status(0) == ObjectiveStatus::Done);
    CHECK_FALSE(world.objectives().winner());  // falta la tropa
}

TEST_CASE("Objetivos: en orden, la interfaz enseña el primer paso que falta y lo que hay que conservar") {
    using realms::sim::Objective;
    using realms::sim::ObjectiveKind;
    const auto make = [](ObjectiveKind k, realms::sim::PlayerId p) {
        Objective o;
        o.kind = k;
        o.player = p;
        return o;
    };
    const std::vector<Objective> objectives{make(ObjectiveKind::Gather, 0), make(ObjectiveKind::Have, 0),
                                            make(ObjectiveKind::Keep, 0), make(ObjectiveKind::Survive, 1),
                                            make(ObjectiveKind::Have, 0)};
    const std::vector<ObjectiveStatus> status{ObjectiveStatus::Done, ObjectiveStatus::Pending,
                                              ObjectiveStatus::Pending, ObjectiveStatus::Pending,
                                              ObjectiveStatus::Pending};
    const auto all = realms::game::objectives_view(objectives, status, 0, false);
    CHECK(all.shown == std::vector<std::size_t>{0, 1, 2, 3, 4});
    CHECK(all.steps == 3);
    CHECK(all.steps_done == 1);
    const auto in_order = realms::game::objectives_view(objectives, status, 0, true);
    CHECK(in_order.shown == std::vector<std::size_t>{0, 1, 2, 3});  // el 4 espera a que se cumpla el 1
    CHECK(in_order.steps == 3);
    // Cumplido un paso posterior antes de tiempo, cuenta, pero se sigue viendo el que falta.
    auto ahead = status;
    ahead[4] = ObjectiveStatus::Done;
    const auto v = realms::game::objectives_view(objectives, ahead, 0, true);
    CHECK(v.shown == std::vector<std::size_t>{0, 1, 2, 3, 4});
    CHECK(v.steps_done == 2);
    // El otro jugador solo ve su parte: el plazo que es suyo, nada de lo del 0.
    CHECK(realms::game::objectives_view(objectives, status, 1, true).shown == std::vector<std::size_t>{3});
    // Estados que no cuadran (aún no llegó el primer tick): nada.
    CHECK(realms::game::objectives_view(objectives, {}, 0, true).shown.empty());
}

TEST_CASE("Objetivos: entran en el hash solo si los hay, y la partida es determinista") {
    const auto with = small_world(std::format(kKnights, 0, 20, 20) + R"(
[[objective]]
player = 0
kind = "destroy"
target = 1
)");
    auto without = with;
    without.scenario.objectives.clear();
    realms::sim::World a(with);
    realms::sim::World b(with);
    realms::sim::World c(without);
    for (realms::sim::World* w : {&a, &b, &c}) {
        w->issue(order(CommandType::Attack, 0, units_of(*w, 0), building_of(*w, 1)));
        for (int t = 0; t < 300; ++t) {
            w->step();
        }
    }
    CHECK(a.state_hash() == b.state_hash());
    CHECK(a.state_hash() != c.state_hash());
}

TEST_CASE("Escenario F4: pinceladas, bosques, bloques, almacenes y objetivos de ida y vuelta") {
    const ScenarioDoc doc = parse(R"(
name = "Con \"comillas\""
briefing = "Dos líneas:\nla segunda."
players = 2
width = 40
height = 30
base = "grassland"
base_level = 2

[[paint]]
at = [5, 5]
to = [[30, 5]]
radius = 1
terrain = "water"
level = 1

[[paint]]
at = [20, 20]
radius = 3
raise = 2

[[forest]]
at = [30, 22]
radius = 5
density = 500

[[unit]]
player = 1
type = "levy"
at = [2, 20]
count = 7
cols = 3

[[player]]
stock = { food = 10 }

[[player]]
stock = { gold = 20, iron = 5 }

[[objective]]
player = 0
kind = "reach"
text = "Ve allí"
unit = "levy"
count = 3
zone = [10, 10, 12, 12]

[[objective]]
player = 1
kind = "survive"
seconds = 90
)");
    const auto& d = game_data();
    const auto agua = d.terrain.find("water");
    REQUIRE(agua);
    const auto at = [&](std::int32_t x, std::int32_t y) { return static_cast<std::size_t>(y * 40 + x); };
    CHECK(doc.params.terrain[at(5, 5)] == *agua);
    CHECK(doc.params.terrain[at(30, 6)] == *agua);
    CHECK(doc.params.terrain[at(5, 8)] != *agua);
    CHECK(doc.params.elevation[at(20, 20)] == 4);
    CHECK(doc.params.elevation[at(20, 24)] == 2);
    const auto units = std::ranges::count(doc.params.placements, realms::sim::ScenarioPlacement::Kind::Unit,
                                          &realms::sim::ScenarioPlacement::kind);
    const auto trees = std::ranges::count(doc.params.placements, realms::sim::ScenarioPlacement::Kind::Node,
                                          &realms::sim::ScenarioPlacement::kind);
    CHECK(units == 7);
    CHECK(trees > 10);
    CHECK(trees < 70);  // densidad 500 por mil en un círculo de radio 5 (~80 casillas)
    REQUIRE(doc.params.stocks.size() == 2);
    CHECK(doc.params.stocks[1][realms::sim::resource_index(realms::sim::Resource::Gold)] == 20);
    REQUIRE(doc.params.objectives.size() == 2);
    CHECK(doc.params.objectives[0].units);
    CHECK(doc.params.objectives[1].ticks == 90 * realms::sim::kTicksPerSecond);
    // Mismo fichero, mismos árboles; y vuelta por el formato del editor.
    CHECK(parse(realms::game::scenario_doc_toml(doc, d)).params.placements.size() == doc.params.placements.size());
    const ScenarioDoc back = parse(realms::game::scenario_doc_toml(doc, d));
    CHECK(back.name == doc.name);
    CHECK(back.briefing == doc.briefing);
    CHECK(back.objective_texts == doc.objective_texts);
    CHECK(back.params.stocks == doc.params.stocks);
    CHECK(back.params.terrain == doc.params.terrain);
    REQUIRE(back.params.objectives.size() == 2);
    CHECK(back.params.objectives[0].type == doc.params.objectives[0].type);
    CHECK(back.params.objectives[0].zone_max.x == 12);
    CHECK(back.params.objectives[1].ticks == doc.params.objectives[1].ticks);
}

TEST_CASE("Brecha: un muro derribado deja escombros que se cruzan; una casa derribada, no") {
    realms::sim::World world(small_world(R"(
[[building]]
player = 1
type = "stone_wall"
at = [12, 12]

[[unit]]
player = 0
type = "ram"
at = [10, 12]
count = 2
cols = 1

[[unit]]
player = 0
type = "ram"
at = [22, 26]
count = 2
cols = 1
)"));
    realms::sim::Snapshot s;
    world.write_snapshot(s);
    std::uint32_t wall = 0;
    std::uint32_t house = 0;
    for (const auto& o : s.objects) {
        const std::string& name = game_data().buildings.types[o.type].name;
        wall = name == "stone_wall" ? o.id : wall;
        house = name == "house" && o.owner == 1 ? o.id : house;
    }
    std::vector<std::uint32_t> near_wall;
    std::vector<std::uint32_t> near_house;
    for (const auto& e : s.entities) {
        (realms::sim::tile_of(e.pos).x < 16 ? near_wall : near_house).push_back(e.id);
    }
    world.issue(order(CommandType::Attack, 0, near_wall, wall));
    world.issue(order(CommandType::Attack, 0, near_house, house));
    const auto& grid = world.movement().grid();
    for (int t = 0; t < 12000 && (!grid.passable({12, 12}) || world.object_at({26, 26}).value_or(0) == house); ++t) {
        world.step();
    }
    world.write_snapshot(s);
    const auto node_at = [&](realms::sim::TileCoord c) -> std::string {
        for (const auto& o : s.objects) {
            if (o.kind == realms::sim::ObjectKind::Resource && o.origin.x == c.x && o.origin.y == c.y) {
                return game_data().nodes.types[o.type].name;
            }
        }
        return {};
    };
    CHECK(node_at({12, 12}) == "stone_breach");
    CHECK(grid.passable({12, 12}));
    CHECK(node_at({26, 26}) == "wood_rubble");
    CHECK_FALSE(grid.passable({26, 26}));
}

TEST_CASE("Escenario F4: un campamento puede empezar abastecido, hasta lo que cabe") {
    realms::sim::World world(small_world(R"(
[[building]]
player = 0
type = "field_camp"
at = [10, 10]
store = { food = 250, iron = 200 }
)"));
    realms::sim::Snapshot s;
    world.write_snapshot(s);
    const auto camp = std::ranges::find_if(s.objects, [](const realms::sim::SnapshotObject& o) {
        return o.kind == realms::sim::ObjectKind::Building && game_data().buildings.types[o.type].name == "field_camp";
    });
    REQUIRE(camp != s.objects.end());
    const auto capacity = game_data().buildings.types[camp->type].type.store_capacity;
    CHECK(camp->store[realms::sim::resource_index(realms::sim::Resource::Food)] == 250);
    CHECK(camp->store[realms::sim::resource_index(realms::sim::Resource::Iron)] == capacity - 250);
}

TEST_CASE("Escenario F4: errores claros") {
    const auto& d = game_data();
    const std::string head = "players = 2\nwidth = 10\nheight = 10\nbase = \"grassland\"\n";
    const auto error = [&](const std::string& rest) {
        const auto r = realms::game::parse_scenario_doc(head + rest, d);
        REQUIRE_FALSE(r.has_value());
        return r.error();
    };
    CHECK(error("[[objective]]\nplayer = 0\nkind = \"ganar\"\n").find("'kind'") != std::string::npos);
    CHECK(error("[[objective]]\nplayer = 0\nkind = \"reach\"\n").find("zone") != std::string::npos);
    CHECK(error("[[objective]]\nplayer = 0\nkind = \"have\"\n").find("have needs") != std::string::npos);
    CHECK(error("[[objective]]\nplayer = 5\nkind = \"survive\"\nseconds = 3\n").find("'player'") != std::string::npos);
    CHECK(error("[[paint]]\nat = [1, 1]\nterrain = \"lava\"\n").find("lava") != std::string::npos);
    CHECK(error("[[unit]]\nplayer = 0\ntype = \"levy\"\nat = [8, 8]\ncount = 9\n").find("off the map") != std::string::npos);
    CHECK(error("[[player]]\nstock = { wheat = 3 }\n").find("wheat") != std::string::npos);
}

TEST_CASE("Campaña: progreso y capítulos desbloqueados") {
    const auto c = realms::game::parse_campaign(R"(
name = "C"
[[chapter]]
id = "a"
title = "A"
scenario = "a.toml"
[[chapter]]
id = "b"
title = "B"
scenario = "b.toml"
)");
    REQUIRE(c.has_value());
    realms::game::Campaign camp = *c;
    camp.id = "c";
    realms::game::CampaignProgress p;
    CHECK(p.unlocked(camp, 0));
    CHECK_FALSE(p.unlocked(camp, 1));
    p.mark_won("c", "a");
    p.mark_won("c", "a");
    CHECK(p.won.size() == 1);
    CHECK(p.unlocked(camp, 1));
    const auto back = realms::game::parse_progress(realms::game::progress_toml(p));
    CHECK(back.won == p.won);
    CHECK(realms::game::parse_progress("esto no es toml [").won.empty());
    CHECK_FALSE(realms::game::parse_campaign("name = \"x\"\n").has_value());
}

// Los capítulos de verdad: se cargan, todo lo colocado cabe, la tropa propia puede llegar
// a las zonas de sus objetivos y, con la IA en los dos bandos, la partida es determinista.
TEST_CASE("Campaña: los capítulos de data/campaigns se cargan y se juegan") {
    const auto& d = game_data();
    std::vector<std::string> errors;
    const auto campaigns = realms::game::load_campaigns(REALMS_DATA_DIR, errors);
    for (const std::string& e : errors) {
        FAIL_CHECK(e);
    }
    REQUIRE_FALSE(campaigns.empty());
    for (const realms::game::Campaign& c : campaigns) {
        for (const realms::game::CampaignChapter& ch : c.chapters) {
            CAPTURE(ch.id);
            CHECK_FALSE(ch.sources.empty());
            CHECK_FALSE(ch.history.empty());
            // Textos propios en español y en inglés (F5); las citas, en su idioma.
            for (const realms::game::LocalizedText* t : {&c.name, &c.intro, &ch.title, &ch.date, &ch.history}) {
                CHECK(t->has("en"));
            }
            for (const auto& src : ch.sources) {
                CHECK(src.work.has("en"));
            }
            const std::string text = read_file(c.dir / ch.scenario);
            REQUIRE_FALSE(text.empty());
            const auto doc = realms::game::parse_scenario_doc(text, d, ch.scenario);
            REQUIRE_MESSAGE(doc.has_value(), (doc ? std::string() : doc.error()));
            CHECK_FALSE(doc->briefing.empty());
            REQUIRE_FALSE(doc->params.objectives.empty());
            CHECK(doc->objective_texts.size() == doc->params.objectives.size());
            CHECK(doc->name.has("en"));
            CHECK(doc->briefing.has("en"));
            for (const auto& t : doc->objective_texts) {
                CHECK(t.has("en"));
            }
            CHECK(std::ranges::find(d.engine.ai_profile_names, ch.rival) != d.engine.ai_profile_names.end());

            realms::game::MatchSettings settings;
            settings.rival = ch.rival;
            settings.fog = ch.fog;
            const auto data = realms::game::with_scenario(d, *doc, settings);
            REQUIRE_MESSAGE(data.has_value(), (data ? std::string() : data.error()));
            realms::sim::World world(data->engine.world);
            realms::sim::Snapshot s;
            world.write_snapshot(s);
            const auto placed = [&](realms::sim::ScenarioPlacement::Kind k) {
                return static_cast<std::size_t>(
                    std::ranges::count(doc->params.placements, k, &realms::sim::ScenarioPlacement::kind));
            };
            // Nada se queda fuera por caer en agua, roca o encima de otra cosa.
            CHECK(s.entities.size() == placed(realms::sim::ScenarioPlacement::Kind::Unit));
            CHECK(s.objects.size() == placed(realms::sim::ScenarioPlacement::Kind::Building) +
                                          placed(realms::sim::ScenarioPlacement::Kind::Node));
            // Zonas de llegar: alcanzables por tierra desde la tropa del jugador.
            const auto& grid = world.movement().grid();
            const auto mine =
                std::ranges::find(s.entities, realms::sim::PlayerId{0}, &realms::sim::SnapshotEntity::owner);
            REQUIRE(mine != s.entities.end());
            const std::uint32_t home = grid.component(realms::sim::tile_of(mine->pos));
            for (const realms::sim::Objective& o : doc->params.objectives) {
                if (o.kind != realms::sim::ObjectiveKind::Reach || o.player != 0) {
                    continue;
                }
                std::int32_t reachable = 0;
                for (std::int32_t y = o.zone_min.y; y <= o.zone_max.y; ++y) {
                    for (std::int32_t x = o.zone_min.x; x <= o.zone_max.x; ++x) {
                        reachable += grid.component({x, y}) == home ? 1 : 0;
                    }
                }
                CHECK(reachable >= o.count);
            }
            // IA en los dos bandos, dos veces: mismo hash; los objetivos siguen sin decidir
            // al principio (nadie gana en el primer minuto).
            auto params = data->engine.world;
            params.ai_players = {{0, params.ai_players.front().profile}, {1, params.ai_players.front().profile}};
            realms::sim::World a(params);
            realms::sim::World b(params);
            for (int t = 0; t < 600; ++t) {
                a.step();
                b.step();
            }
            CHECK(a.state_hash() == b.state_hash());
            CHECK_FALSE(a.objectives().winner());
        }
    }
}

namespace {

// Jugador con guion para los capítulos: la tropa del jugador 0 recorre `route` en
// ataque-movimiento (pasa al punto siguiente cuando la mitad ha llegado cerca) y la IA
// juega el otro bando. Devuelve el ganador (o -1), el tick y la tropa que le queda.
struct Outcome {
    int winner = -1;
    realms::sim::Tick tick = 0;
    std::size_t army = 0;
    std::size_t army_start = 0;
};

Outcome scripted(const std::string& chapter, const std::vector<realms::sim::TileCoord>& route,
                                       int max_ticks) {
    const auto& d = game_data();
    std::vector<std::string> errors;
    const auto campaigns = realms::game::load_campaigns(REALMS_DATA_DIR, errors);
    const auto navas = std::ranges::find(campaigns, std::string("navas"), &realms::game::Campaign::id);
    REQUIRE(navas != campaigns.end());
    const realms::game::Campaign& c = *navas;
    const auto ch = std::ranges::find(c.chapters, chapter, &realms::game::CampaignChapter::id);
    const auto doc = realms::game::parse_scenario_doc(read_file(c.dir / ch->scenario), d);
    realms::game::MatchSettings settings;
    settings.rival = ch->rival;
    settings.fog = ch->fog;
    const auto data = realms::game::with_scenario(d, *doc, settings);
    realms::sim::World world(data->engine.world);
    std::size_t leg = 0;
    realms::sim::Snapshot s;
    Outcome out;
    for (int t = 0; t < max_ticks && !world.objectives().winner() && !world.objectives().lost(0); ++t) {
        if (t % 100 == 0) {
            world.write_snapshot(s);
            std::vector<std::uint32_t> army;
            int near = 0;
            for (const auto& e : s.entities) {
                const auto& ut = d.units.types[e.type];
                // Todo lo que pelea: tropa, arietes y zapadores; no aldeanos, bagaje ni cirujanos.
                if (e.owner != 0 || ut.type.worker || ut.type.convoy_capacity > 0 || ut.type.care_skill > 0) {
                    continue;
                }
                army.push_back(e.id);
                const auto tile = realms::sim::tile_of(e.pos);
                near += std::abs(tile.x - route[leg].x) + std::abs(tile.y - route[leg].y) <= 8 ? 1 : 0;
            }
            out.army = army.size();
            out.army_start = std::max(out.army_start, army.size());
            if (leg + 1 < route.size() && near * 2 >= static_cast<int>(army.size())) {
                ++leg;
            }
            if (t % 400 == 0 || near * 2 >= static_cast<int>(army.size())) {
                world.issue(order(CommandType::AttackMove, 0, army, realms::sim::kNoObject, route[leg]));
            }
        }
        world.step();
    }
    const auto w = world.objectives().winner();
    out.winner = w ? static_cast<int>(*w) : -1;
    out.tick = world.tick();
    return out;
}

}  // namespace

// Equilibrio del capítulo 3: el guion más simple (todo el ejército en ataque-movimiento,
// sin formaciones) gana por la senda del oeste y se deja el ejército forzando el puerto
// guardado. Es lo que cuenta la historia: el paso lo decide todo.
// Lenta sin optimizar: corre en Release (trabajo de banco del CI).
#ifdef NDEBUG
constexpr bool kSlowSkipped = false;
#else
constexpr bool kSlowSkipped = true;
#endif

TEST_CASE("Campaña: Las Navas se gana por la senda del oeste y no por el puerto guardado" *
          doctest::skip(kSlowSkipped)) {
    const Outcome west = scripted("navas", {{15, 30}, {18, 41}, {11, 46}, {19, 51}, {15, 62}, {64, 80}, {64, 93}},
                                  2700 * realms::sim::kTicksPerSecond);
    MESSAGE("senda: ganador ", west.winner, " en el tick ", west.tick, ", tropa ", west.army, " de ", west.army_start);
    CHECK(west.winner == 0);
    const Outcome pass = scripted("navas", {{64, 30}, {64, 62}, {64, 80}, {64, 93}}, 10'000);
    MESSAGE("puerto: tropa ", pass.army, " de ", pass.army_start, " en el tick ", pass.tick);
    CHECK(pass.winner == -1);
    CHECK(pass.army * 2 < pass.army_start);
}

// Capítulo 2: con un plan sensato (la tropa en guardia junto al campamento, que las
// carretas abastecen desde Malagón; los arietes a la puerta y, abierta la brecha, todos
// a por el alcázar) se toma Calatrava antes del plazo.
TEST_CASE("Campaña: Calatrava se toma con arietes, campamento abastecido y asalto por la brecha" *
          doctest::skip(kSlowSkipped)) {
    const auto& d = game_data();
    std::vector<std::string> errors;
    const auto campaigns = realms::game::load_campaigns(REALMS_DATA_DIR, errors);
    const auto navas = std::ranges::find(campaigns, std::string("navas"), &realms::game::Campaign::id);
    REQUIRE(navas != campaigns.end());
    const realms::game::Campaign& c = *navas;
    const auto ch = std::ranges::find(c.chapters, "calatrava", &realms::game::CampaignChapter::id);
    const auto doc = realms::game::parse_scenario_doc(read_file(c.dir / ch->scenario), d);
    realms::game::MatchSettings settings;
    settings.rival = ch->rival;
    const auto data = realms::game::with_scenario(d, *doc, settings);
    realms::sim::World world(data->engine.world);
    realms::sim::Snapshot s;
    bool breached = false;
    for (int t = 0; t < 36000 && !world.objectives().winner() && !world.objectives().lost(0); ++t) {
        if (t % 100 == 0) {
            world.write_snapshot(s);
            std::uint32_t gate = realms::sim::kNoObject;
            for (const auto& o : s.objects) {
                if (o.kind == realms::sim::ObjectKind::Building && o.owner == 1 &&
                    d.buildings.types[o.type].name == "wall_gate") {
                    gate = o.id;
                }
            }
            std::vector<std::uint32_t> rams;
            std::vector<std::uint32_t> army;
            std::vector<std::uint32_t> carts;
            std::uint32_t camp = realms::sim::kNoObject;
            for (const auto& o : s.objects) {
                if (o.kind == realms::sim::ObjectKind::Building && o.owner == 0 &&
                    d.buildings.types[o.type].name == "field_camp") {
                    camp = o.id;
                }
            }
            for (const auto& e : s.entities) {
                const auto& ut = d.units.types[e.type];
                if (e.owner == 0 && ut.type.convoy_capacity > 0) {
                    carts.push_back(e.id);
                }
                if (e.owner != 0 || ut.type.worker || ut.type.convoy_capacity > 0) {
                    continue;
                }
                (ut.name == "ram" ? rams : army).push_back(e.id);
            }
            if (t == 0) {
                world.issue(order(CommandType::Convoy, 0, carts, camp));
            }
            if (gate == realms::sim::kNoObject && !breached) {
                breached = true;
            }
            // Los que tienen hambre, al campamento; los demás, en guardia junto a él o al asalto.
            std::vector<std::uint32_t> fed;
            std::vector<std::uint32_t> hungry;
            for (const std::uint32_t id : army) {
                const auto it = std::ranges::find(s.entities, id, &realms::sim::SnapshotEntity::id);
                (it->hungry || it->rations <= 1 ? hungry : fed).push_back(id);
            }
            if (!hungry.empty()) {
                world.issue(order(CommandType::Move, 0, hungry, realms::sim::kNoObject, {57, 74}));
            }
            if (t % 400 == 0) {
                if (!breached) {
                    world.issue(order(CommandType::Attack, 0, rams, gate));
                    world.issue(order(CommandType::AttackMove, 0, fed, realms::sim::kNoObject, {62, 74}));
                } else {
                    // Los arietes, al alcázar; la tropa limpia el recinto y luego también va a por él.
                    std::uint32_t keep = realms::sim::kNoObject;
                    for (const auto& o : s.objects) {
                        if (o.kind == realms::sim::ObjectKind::Building && o.owner == 1 &&
                            d.buildings.types[o.type].name == "town_centre") {
                            keep = o.id;
                        }
                    }
                    world.issue(order(CommandType::Attack, 0, rams, keep));
                    world.issue(t % 1200 == 0
                                    ? order(CommandType::Attack, 0, fed, keep)
                                    : order(CommandType::AttackMove, 0, fed, realms::sim::kNoObject, {88, 74}));
                }
            }
        }
        world.step();
    }
    const auto w = world.objectives().winner();
    MESSAGE("calatrava: ganador ", w ? static_cast<int>(*w) : -1, " en el tick ", world.tick());
    CHECK(breached);
    REQUIRE(w);
    CHECK(*w == 0);
}

// Capítulo 1: con la economía en manos de la IA y la tropa enviada al campo de la reunión
// en cuanto hay 30, ese objetivo se cumple bastante antes del plazo (los puentes llevan
// al otro lado del Tajo y la población da para el ejército).
TEST_CASE("Campaña: en Toledo se puede reunir la hueste al otro lado del Tajo" * doctest::skip(kSlowSkipped)) {
    const auto& d = game_data();
    std::vector<std::string> errors;
    const auto campaigns = realms::game::load_campaigns(REALMS_DATA_DIR, errors);
    const auto navas = std::ranges::find(campaigns, std::string("navas"), &realms::game::Campaign::id);
    REQUIRE(navas != campaigns.end());
    const realms::game::Campaign& c = *navas;
    const auto doc = realms::game::parse_scenario_doc(read_file(c.dir / "1_toledo.toml"), d);
    realms::game::MatchSettings settings;
    settings.rival = "normal";
    const auto data = realms::game::with_scenario(d, *doc, settings);
    auto params = data->engine.world;
    params.ai_players = {{0, params.ai_players.front().profile}};
    realms::sim::World world(params);
    realms::sim::Snapshot s;
    while (world.objectives().status()[1] != ObjectiveStatus::Done && world.tick() < 2400 * 20) {
        if (world.tick() % 200 == 0) {
            world.write_snapshot(s);
            std::vector<std::uint32_t> army;
            for (const auto& e : s.entities) {
                if (e.owner == 0 && d.units.types[e.type].type.morale_resolve > 0) {
                    army.push_back(e.id);
                }
            }
            if (army.size() >= 30) {
                world.issue(order(CommandType::Move, 0, army, realms::sim::kNoObject, {65, 81}));
            }
        }
        world.step();
    }
    MESSAGE("toledo: tropa reunida en el minuto ", world.tick() / 1200);
    CHECK(world.objectives().status()[1] == ObjectiveStatus::Done);
    CHECK(world.tick() < 30 * 1200);
    CHECK_FALSE(world.objectives().winner());
}

// Tutorial (H1): se puede terminar jugando normal. La IA "facil" hace de aprendiz contra la
// guarnición de la algara: cumple los pasos y gana. Se apunta cuándo cumple cada uno.
TEST_CASE("Tutorial: la IA fácil, de aprendiz, cumple todos los pasos y gana" * doctest::skip(kSlowSkipped)) {
    const auto& d = game_data();
    std::vector<std::string> errors;
    const auto campaigns = realms::game::load_campaigns(REALMS_DATA_DIR, errors);
    const auto tutorial = std::ranges::find(campaigns, std::string("tutorial"), &realms::game::Campaign::id);
    REQUIRE(tutorial != campaigns.end());
    REQUIRE_FALSE(tutorial->chapters.empty());
    const auto& ch = tutorial->chapters.front();
    const auto doc = realms::game::parse_scenario_doc(read_file(tutorial->dir / ch.scenario), d);
    REQUIRE(doc.has_value());
    CHECK(doc->objectives_in_order);
    realms::game::MatchSettings settings;
    settings.rival = ch.rival;
    const auto data = realms::game::with_scenario(d, *doc, settings);
    REQUIRE(data.has_value());
    auto params = data->engine.world;
    const auto& names = data->engine.ai_profile_names;
    const auto easy = std::ranges::find(names, std::string("easy"));
    REQUIRE(easy != names.end());
    params.ai_players.push_back({0, static_cast<std::uint8_t>(easy - names.begin())});
    realms::sim::World world(params);
    std::vector<realms::sim::Tick> done_at(doc->params.objectives.size(), 0);
    constexpr int kLimit = 40 * 60 * 20;  // 40 minutos
    while (!world.objectives().winner() && !world.objectives().lost(0) && world.tick() < kLimit) {
        world.step();
        for (std::size_t i = 0; i < done_at.size(); ++i) {
            if (done_at[i] == 0 && world.objectives().status()[i] == ObjectiveStatus::Done) {
                done_at[i] = world.tick();
            }
        }
    }
    for (std::size_t i = 0; i < done_at.size(); ++i) {
        MESSAGE("paso ", i + 1, " (", doc->objective_texts[i].get(), "): ", done_at[i] / 20, " s");
    }
    MESSAGE("tutorial: ganador ", world.objectives().winner() ? static_cast<int>(*world.objectives().winner()) : -1,
            " en el minuto ", world.tick() / 1200);
    REQUIRE(world.objectives().winner());
    CHECK(*world.objectives().winner() == 0);
    CHECK(world.tick() < kLimit);
}

TEST_CASE("Campaign: texts show in the chosen language, or in English") {
    // A made-up language in a temporary data folder.
    const auto dir = std::filesystem::temp_directory_path() / "realms_test_lang";
    std::filesystem::create_directories(dir / realms::game::kLangDir);
    std::ofstream(dir / realms::game::kLangDir / "xx.toml") << "language = \"Test\"\n";
    realms::game::LocalizedText t("Hello");
    t.set("xx", "HELLO");
    REQUIRE(realms::game::set_language(dir, "xx").has_value());
    CHECK(t.get() == "HELLO");
    CHECK(realms::game::LocalizedText("English only").get() == "English only");
    REQUIRE(realms::game::set_language(REALMS_DATA_DIR, "en").has_value());
    CHECK(t.get() == "Hello");
    // Round trip through the scenario format, with two languages.
    realms::game::ScenarioDoc doc = parse(R"(
name = { en = "Test", xx = "TEST" }
players = 2
width = 8
height = 8
base = "grassland"
briefing.en = "One"
briefing.xx = "ONE"
)");
    CHECK(doc.name.base() == "Test");
    CHECK(doc.briefing.all().at("xx") == "ONE");
    const auto back = parse(realms::game::scenario_doc_toml(doc, game_data()));
    CHECK(back.name == doc.name);
    CHECK(back.briefing == doc.briefing);
}
