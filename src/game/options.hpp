#pragma once

// Player options (F5): language, screen, volume and keys. They are not match
// data (they do not travel in replays or over the network): the default values are in
// data/options.toml and whatever the player changes, in options.toml next to the executable,
// with the same format (anything missing there is taken from data/).
//
//   language = "en"                   # data/lang/<code>.toml
//   fullscreen = false
//   width = 1600                      # window
//   height = 900
//   resolutions = [[1280, 720], ...]  # only in data/: the ones offered
//   [volume] master = 80, effects = 80, music = 40     # per cent
//   [keys] camera_left = "Left", ...  # SDL key names ("A", "Space", "F5")

#include <array>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace realms::game {

inline constexpr std::string_view kOptionsFile = "options.toml";

enum class KeyAction : std::uint8_t {
    CameraLeft,
    CameraRight,
    CameraUp,
    CameraDown,
    CameraLeftAlt,
    CameraRightAlt,
    CameraUpAlt,
    CameraDownAlt,
    LastAlert,
    QuickSave,
    Menu,
    Debug,
    Help,
    Count,
};

inline constexpr std::size_t kKeyActionCount = static_cast<std::size_t>(KeyAction::Count);

// Names of the actions in the files, in KeyAction order.
inline constexpr std::array<std::string_view, kKeyActionCount> kKeyActionIds{
    "camera_left",     "camera_right",     "camera_up",  "camera_down", "camera_left_alt",
    "camera_right_alt", "camera_up_alt",   "camera_down_alt", "last_alert", "quick_save",
    "menu",            "debug",            "help",
};

struct Options {
    std::string language;
    bool fullscreen = false;
    std::int32_t width = 0;
    std::int32_t height = 0;
    std::vector<std::pair<std::int32_t, std::int32_t>> resolutions;
    std::int32_t master_percent = 0;
    std::int32_t effects_percent = 0;
    std::int32_t music_percent = 0;
    std::array<std::string, kKeyActionCount> keys;

    [[nodiscard]] const std::string& key(KeyAction a) const { return keys[static_cast<std::size_t>(a)]; }
};

// With base = nullptr, the file must bring everything (data/options.toml); with base, whatever
// is missing is taken from it (the player's).
[[nodiscard]] std::expected<Options, std::string> parse_options(std::string_view text, const Options* base,
                                                              std::string_view source = "<memory>");
// What is saved for the player (without the list of resolutions).
[[nodiscard]] std::string options_toml(const Options& o);

}  // namespace realms::game
