#pragma once

// Start-up configuration, read from data/. No tunable parameter lives in the code.

#include <array>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "audio/sound_spec.hpp"
#include "game/i18n.hpp"
#include "game/lockstep.hpp"
#include "render/art.hpp"
#include "render/view_params.hpp"
#include "sim/world.hpp"

namespace realms::game {

// --- data/terrain.toml ---------------------------------------------------------

struct TerrainInfo {
    std::string name;
    bool passable = false;
    std::array<std::uint8_t, 3> color{};  // RGB provisional
    std::int32_t speed_percent = 100;        // B2: marching speed
    std::int32_t arrow_cover_percent = 100;  // B2: projectile damage that gets through
    bool charge = false;                     // B2: cavalry can charge
    bool buildable = true;                   // can be built on (not on a ford)
};

struct TerrainCatalog {
    // The index in the vector is the TerrainId.
    std::vector<TerrainInfo> types;

    [[nodiscard]] std::optional<sim::TerrainId> find(std::string_view name) const;
};

// --- data/units.toml -----------------------------------------------------------

struct UnitInfo {
    std::string name;
    std::string label;  // initial drawn on the marker
    sim::UnitType type;
    std::array<std::uint8_t, 3> color{};  // RGB provisional
};

struct UnitCatalog {
    // The index in the vector is the UnitTypeId.
    std::vector<UnitInfo> types;
    // Armour classes ("classes" in units.toml); the index is the ArmorClassId.
    std::vector<std::string> classes;

    [[nodiscard]] std::optional<sim::UnitTypeId> find(std::string_view name) const;
    [[nodiscard]] std::optional<sim::ArmorClassId> find_class(std::string_view name) const;
};

// --- Resources ------------------------------------------------------------------

// Name of each resource in the data files (cost keys, "resource = ...").
[[nodiscard]] std::string_view resource_key(sim::Resource r) noexcept;
[[nodiscard]] std::optional<sim::Resource> find_resource(std::string_view key) noexcept;

// --- data/resources.toml ---------------------------------------------------------

struct NodeInfo {
    std::string name;
    sim::ResourceNodeType type;
    std::array<std::uint8_t, 3> color{};
};

struct NodeCatalog {
    std::vector<NodeInfo> types;  // the index is the NodeTypeId

    [[nodiscard]] std::optional<sim::NodeTypeId> find(std::string_view name) const;
};

// --- data/buildings.toml ---------------------------------------------------------

struct BuildingInfo {
    std::string name;
    sim::BuildingType type;
    std::array<std::uint8_t, 3> color{};
};

// Blacksmith upgrade (C1).
struct UpgradeInfo {
    std::string name;
    std::string label;  // name that is shown
    sim::UpgradeType type;
};

struct BuildingCatalog {
    std::vector<BuildingInfo> types;  // the index is the BuildingTypeId
    std::vector<UpgradeInfo> upgrades;  // the index is the UpgradeId (optional in the file)

    [[nodiscard]] std::optional<sim::BuildingTypeId> find(std::string_view name) const;
};

// --- data/scenarios/*.toml -------------------------------------------------------

enum class ScenarioAction : std::uint8_t { Move, Gather, Build, Train };

// Order of a script, at the start of a tick. first and count choose the player's units by
// their creation order. Move: to target. Gather: to the node of the resource nearest to those
// units. Build: place building next to the player's first building and
// build it with them. Train: queue count units of type unit in the player's first
// building of type building.
struct ScenarioOrder {
    sim::Tick tick = 0;
    ScenarioAction action = ScenarioAction::Move;
    sim::PlayerId player = 0;
    std::int32_t first = 0;
    std::int32_t count = 0;
    sim::TileCoord target;
    sim::Resource resource = sim::Resource::Food;
    sim::BuildingTypeId building = 0;
    sim::UnitTypeId unit = 0;
};

struct Scenario {
    std::vector<ScenarioOrder> orders;
    // build: the site is searched for in rings starting gap tiles from the reference
    // building, up to search_radius.
    std::int32_t build_gap_tiles = 0;
    std::int32_t build_search_radius_tiles = 0;
};

// --- data/config/engine.toml ---------------------------------------------------

struct WindowConfig {
    std::string title;
    std::int32_t width = 0;
    std::int32_t height = 0;
    bool vsync = true;
};

struct LoopConfig {
    std::int32_t max_ticks_per_frame = 0;
};

struct CameraConfig {
    std::int32_t scroll_keys_px_per_s = 0;
    std::int32_t scroll_edge_px_per_s = 0;
    std::int32_t edge_margin_px = 0;
};

struct SelectionConfig {
    std::int32_t drag_threshold_px = 0;
    std::int32_t click_radius_px = 0;
};

// Replays (M5).
struct ReplayConfig {
    std::int32_t checkpoint_interval_ticks = 0;  // state hash recorded every so many ticks
    std::string directory;                       // automatic recording, next to the executable
    std::vector<std::int32_t> speeds;            // player speed multipliers
};

// Map type (F3): what changes compared with [map].
struct MapPreset {
    std::string name;
    std::int32_t rivers = 0;
    std::int32_t river_width_tiles = 0;
    std::int32_t fords = 0;
    // Mirror: with two players, one's half is reflected through the centre onto the
    // other's (both start with the same around them).
    bool mirror = false;
};

// Networked matches (E1), section [net].
struct NetConfig {
    LockstepConfig lockstep;
    std::int32_t poll_wait_ms = 0;  // maximum wait per round while orders are missing
    std::int32_t default_port = 0;  // port the menu and the lobby suggest
    std::string default_address;    // address the menu suggests when joining
    ProbeConfig probe;
};

// Settings of a match chosen in the menu. They travel as one more data file
// (config/match.toml) so the replay and the saved game carry them.
struct MatchSettings {
    std::uint64_t seed = 0;     // map and setup
    std::string rival;          // AI profile of the players the AI controls
    bool fog = true;            // fog of war
    // Networked matches (E2): "human" or "ai" per seat, from 0 onwards. Empty: the
    // players of engine.toml as they are.
    std::vector<std::string> seats;
    std::string map;  // map type (F3, [[map.preset]]); empty: that of engine.toml
    std::string season;  // H2: season ([[season.kind]]); empty: that of engine.toml
};

inline constexpr std::string_view kMatchSettingsFile = "config/match.toml";

// TOML text of some settings.
[[nodiscard]] std::string match_settings_toml(const MatchSettings& s);

// data/config/engine.toml, section [alerts] (alerts to the player).
struct AlertParams {
    std::int32_t cooldown_ticks = 0;  // the same alert, in the same zone, is not repeated sooner
    std::int32_t zone_tiles = 1;      // zone size for the wait
    std::int32_t show_ticks = 0;      // time on screen
    std::int32_t max_shown = 1;
};

struct EngineConfig {
    WindowConfig window;
    LoopConfig loop;
    sim::WorldParams world;
    render::ViewParams view;
    CameraConfig camera;
    SelectionConfig selection;
    ReplayConfig replay;
    NetConfig net;
    AlertParams alerts;
    std::vector<std::array<std::uint8_t, 3>> player_colors;  // by PlayerId
    // All the seats of [[player]], also the open ones (E2): start and colour.
    std::vector<sim::TileCoord> seat_starts;
    std::vector<MapPreset> map_presets;  // F3
    std::vector<std::array<std::uint8_t, 3>> seat_colors;
    std::vector<std::string> hero_names;                     // by CombatParams index
    std::vector<std::string> ai_profile_names;               // by AiParams::profiles index
    std::vector<std::string> season_names;                   // H2: by SeasonParams::seasons index
};

// Errors are readable texts that name the file and the key that fails.
std::expected<TerrainCatalog, std::string> parse_terrain_catalog(std::string_view toml_text,
                                                                 std::string_view source_name = "<memory>");
std::expected<UnitCatalog, std::string> parse_unit_catalog(std::string_view toml_text,
                                                           std::string_view source_name = "<memory>");
std::expected<NodeCatalog, std::string> parse_node_catalog(std::string_view toml_text,
                                                           std::string_view source_name = "<memory>");
// Buildings name the units they produce.
std::expected<BuildingCatalog, std::string> parse_building_catalog(std::string_view toml_text,
                                                                   const UnitCatalog& units,
                                                                   std::string_view source_name = "<memory>");

// Catalogues against which the names in the configuration files are resolved.
struct Catalogs {
    const TerrainCatalog& terrain;
    const UnitCatalog& units;
    const BuildingCatalog& buildings;
    const NodeCatalog& nodes;
};

std::expected<Scenario, std::string> parse_scenario(std::string_view toml_text,
                                                                      const Catalogs& catalogs,
                                                                      std::string_view source_name = "<memory>");

// The map bands name terrains, the demo and the setup name units,
// buildings and nodes: they are resolved against the catalogues, which also provide
// passability and types to the simulation.
std::expected<EngineConfig, std::string> parse_engine_config(std::string_view toml_text, const Catalogs& catalogs,
                                                             std::string_view source_name = "<memory>");

// Data file in text, with its path relative to data/ (separator '/'). Replays
// carry a copy of all of them: they are played with the data they were played with.
struct DataFile {
    std::string path;
    std::string text;

    friend bool operator==(const DataFile&, const DataFile&) = default;
};

struct GameData {
    std::vector<DataFile> files;  // the texts everything else comes from
    TerrainCatalog terrain;
    UnitCatalog units;
    NodeCatalog nodes;
    BuildingCatalog buildings;
    EngineConfig engine;
    Scenario headless_scenario;
    render::ArtSpec art;  // F1; empty if the data bring no art.toml (old replays)
    audio::SoundSpec sound;  // F2; empty if they bring no sound.toml
    LocalizedText scenario_name;                 // F3: hand-made scenario (empty: generated map)
    LocalizedText scenario_briefing;             // F4: what is told before playing
    std::vector<LocalizedText> objective_texts;  // F4: one per scenario objective
    bool objectives_in_order = false;            // H1: tutorial, objectives one at a time
};

// data/art.toml: how each type is painted (F1). Every type in the catalogues must have its art.
std::expected<render::ArtSpec, std::string> parse_art_spec(std::string_view toml_text, const Catalogs& catalogs,
                                                          std::string_view source_name = "<memory>");

// data/sound.toml: effect recipes, music and what plays with each event (F2).
std::expected<audio::SoundSpec, std::string> parse_sound_spec(std::string_view toml_text,
                                                             std::string_view source_name = "<memory>");

// Paths of the data files, in the order in which they are parsed.
[[nodiscard]] std::span<const std::string_view> data_file_paths() noexcept;

// Reads the files of data_file_paths() under data_dir, without parsing them.
std::expected<std::vector<DataFile>, std::string> read_data_files(const std::filesystem::path& data_dir);

// Parses the texts (from disk or from a replay). They must all be there.
// The base data with these match settings (they replace whatever there was).
std::expected<GameData, std::string> with_match_settings(const GameData& base, const MatchSettings& settings);
// The same with the TOML text already written (the one that comes from the host of a networked match).
std::expected<GameData, std::string> with_match_settings_text(const GameData& base, std::string text);
std::expected<GameData, std::string> parse_game_data(std::vector<DataFile> files);

// read_data_files + parse_game_data.
std::expected<GameData, std::string> load_game_data(const std::filesystem::path& data_dir);

}  // namespace realms::game
