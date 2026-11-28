#pragma once

// Hand-made scenarios (F3): format, capture of a generated map, and edits.
//
// A scenario is a TOML file (the editor saves them in scenarios/) that, when played,
// travels with the match data as config/scenario.toml: the replay and the
// networked match carry it inside.
//
//   name = "..."
//   players = 2
//   width = 128
//   height = 128
//   terrain = ["abcc...", ...]    # one letter per tile: a = terrain 0 of terrain.toml
//   elevation = ["0012...", ...]  # one digit per tile: height level
//   [[building]] player = 0, type = "town_centre", at = [x, y]   (origin)
//   [[node]] type = "tree", at = [x, y]                            (origin)
//   [[unit]] player = 0, type = "villager", at = [x, y]              (tile)
//
// To write scenarios by hand (F4), instead of terrain and elevation, this also works:
//
//   base = "grassland"                  # terrain of the whole map
//   base_level = 1                    # and its height
//   [[paint]] at = [x, y], radius = 3, to = [[x, y], ...]   # stroke of diamonds
//             terrain = "rock", raise = 1 | level = 2        # what it does in each diamond
//   [[forest]] at = [x, y], radius = 9, density = 400, type = "tree"   # (per thousand)
//   [[unit]] ... count = 12, cols = 4  # a block of units from at, row by row
//
// and, in any scenario:
//
//   briefing = "..."                  # what is told before playing
//   objectives_in_order = true        # tutorial: the interface shows the steps one at a time
//   season = "winter"               # season of the scenario (H2, [[season.kind]])
//   [[player]] stock = { food = 300, wood = 200 }   # starting store, in order
//   [[building]] ... store = { food = 240 }           # camp already supplied
//   [[objective]] player = 0, kind = "destroy", text = "...", target = 1,
//                 building = "stone_tower" | unit = "knight" | unit = "*",
//                 zone = [x0, y0, x1, y1], count = 10, resource = "food", seconds = 900
//   kind: destroy, keep, survive, reach, assemble (have in the store), defeat,
//         have (units or finished buildings) and gather (what was gathered since the start)
//         (sim/objectives.hpp)

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "game/config.hpp"
#include "game/i18n.hpp"
#include "sim/world.hpp"

namespace realms::game {

inline constexpr std::string_view kScenarioFile = "config/scenario.toml";

struct ScenarioDoc {
    LocalizedText name;
    LocalizedText briefing;
    sim::ScenarioParams params;
    std::vector<LocalizedText> objective_texts;  // one per objective of params.objectives
    // objectives_in_order = true (a tutorial): the interface shows one's own objectives
    // one at a time, in file order. The rules do not change: they are fulfilled the same way.
    bool objectives_in_order = false;
    // season = "summer" (H2): the season of the scenario; it prevails over the menu's. Empty: the
    // menu's or that of engine.toml.
    std::string season;
};

// Which objectives the interface shows to player `local`: their own and the pending deadlines
// of the others, in scenario order. With `in_order` (a tutorial), of their steps still to
// fulfil only the first; the keep ones are conditions, not steps, and are always shown.
struct ObjectivesView {
    std::vector<std::size_t> shown;  // indices in scenario order
    std::size_t steps = 0;           // steps of the player (all of theirs except keep)
    std::size_t steps_done = 0;
};
[[nodiscard]] ObjectivesView objectives_view(std::span<const sim::Objective> objectives,
                                             std::span<const sim::ObjectiveStatus> status, sim::PlayerId local,
                                             bool in_order);

// Name of an objective kind in the files ("destroy"...).
[[nodiscard]] std::string_view objective_kind_key(sim::ObjectiveKind k) noexcept;

[[nodiscard]] std::expected<ScenarioDoc, std::string> parse_scenario_doc(std::string_view text, const GameData& data,
                                                                       std::string_view source = "<memory>");
[[nodiscard]] std::string scenario_doc_toml(const ScenarioDoc& doc, const GameData& data);

// What there is in a world (map, buildings, resources, units) as a scenario: the starting
// point of the editor.
[[nodiscard]] ScenarioDoc scenario_from_world(const sim::World& world, std::string name, std::int32_t players);

// Data of a match with this scenario: settings with one seat per player of the
// scenario (player 0, human; the others, the AI with the rival from settings).
[[nodiscard]] std::expected<GameData, std::string> with_scenario(const GameData& base, const ScenarioDoc& doc,
                                                                MatchSettings settings);

// Symmetric map for two players: player 0's half (relative to the diagonal
// x + y = width - 1) is reflected through the centre onto the other, with player 1 in
// player 0's place. Whatever crosses the diagonal is removed (its two copies would overlap). Only
// for square two-player maps; otherwise, it returns the scenario as it is.
[[nodiscard]] ScenarioDoc mirrored_scenario(const ScenarioDoc& doc, const GameData& data);

// --- Ediciones -------------------------------------------------------------------

// Terrain in a diamond of radius radius around center.
void paint_terrain(sim::ScenarioParams& s, sim::TileCoord center, std::int32_t radius, sim::TerrainId terrain);
// Raises (delta > 0) or lowers the height in the diamond, without leaving [0, max_level].
void raise(sim::ScenarioParams& s, sim::TileCoord center, std::int32_t radius, std::int32_t delta,
           std::int32_t max_level);
// Removes the last thing placed that occupies the tile (units first). False if there is nothing.
bool erase_at(sim::ScenarioParams& s, sim::TileCoord tile, const GameData& data);

}  // namespace realms::game
