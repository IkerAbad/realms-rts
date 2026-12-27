#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

#include "game/config.hpp"

namespace realms::game {

struct LaunchOptions {
    std::filesystem::path data_dir;
    bool headless = false;
    // Headless mode only: number of ticks to simulate before exiting.
    std::int64_t headless_ticks = 0;
    // With a window: exit after this number of frames (0 = no limit). Smoke test.
    std::int64_t max_frames = 0;
    std::filesystem::path record;         // headless: record the replay here
    std::filesystem::path replay;         // watch this replay with a window
    std::filesystem::path verify_replay;  // replay it without a window and check its hashes
    std::filesystem::path load;           // load this saved game (.sav) and carry on playing
    // Networked match without a window (E1): host on this port or guest of this address.
    std::optional<std::uint16_t> host_port;
    std::uint8_t net_players = 2;  // host: players in total, including itself
    std::string join_host;
    std::uint16_t join_port = 0;
    // Error reports (G3): where they are written (empty: reports/ next to the executable).
    std::filesystem::path report_dir;
    // Only to test the reports: without a window, trigger a crash at this tick.
    std::int64_t crash_at = -1;
};

// Parses argv. Returns nullopt and writes the help if the arguments are not valid.
std::optional<LaunchOptions> parse_arguments(int argc, char** argv);

struct Replay;

// Simulates without a window or GPU and writes the final hash. The CI uses it. With record not empty,
// it records the match to that file.
// crash_at >= 0: triggers a crash at that tick (test of the error reports, G3).
int run_headless(const GameData& data, std::int64_t ticks, const std::filesystem::path& record,
                 std::int64_t crash_at = -1);

// Networked match without a window: the host waits for the guests and sets the length
// (ticks); each one gives test orders to their player ([net.probe]) and the AI plays inside
// the simulation. Writes the final hash; 0 if everyone ends with the same one.
int run_net_headless(const GameData& data, const LaunchOptions& options);

// Networked match with a window without going through the menu (smoke tests): the host
// starts as soon as options.net_players players gather, all human.
int run_net_windowed(const GameData& base, const LaunchOptions& options);

// Interactive loop with a window, rendering and fixed step. Without replay, a new match that
// records itself in data.engine.replay.directory; with it, a player without orders.
// With resume, it continues the saved game it is (replayed at full speed at the start).
int run_windowed(const GameData& data, std::int64_t max_frames, const Replay* replay = nullptr,
                 const Replay* resume = nullptr);

// Start menu (new match with seed, rival and fog; load; replays) and,
// when each match ends, back to it. It is what opens without arguments.
// data_dir: where the campaigns also come from (F4).
int run_interactive(const GameData& base, const std::filesystem::path& data_dir);

// Loads a saved game with the data it carries inside and continues it with a window.
int run_load(const std::filesystem::path& path, std::int64_t max_frames);

// Loads the replay with the data it carries inside and plays it with a window.
int run_replay(const std::filesystem::path& path, std::int64_t max_frames);

// Plays the replay without a window and compares all its hashes. 0 if they match.
int run_verify_replay(const std::filesystem::path& path);

}  // namespace realms::game
