#pragma once

// Replays (M5). A replay stores the minimum needed to rebuild the match: a
// copy of the data files and the orders of the human players, each one with
// the tick in which it was issued. The AI lives inside the simulation and is deterministic: its
// orders are not recorded, they are generated again. Every checkpoint_interval_ticks
// the state hash is recorded; when playing back, the first different hash locates the divergence.
//
// Binary .rep format, all in explicit little-endian:
//   "RTSREP\0\0", u32 version, u64 hash of the data,
//   u32 files { str path, str text },
//   u32 orders { u32 tick issued, order },
//   u32 checkpoints { u32 tick, u64 hash },
//   u32 final tick, u64 final hash,
//   u64 FNV-1a of all the preceding bytes.
// An order: u32 tick, u8 player, u8 type, u32 n + n x u32 units, i32 x, i32 y,
// u32 object, u8 kind. A str: u32 length + bytes.

#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "game/config.hpp"
#include "sim/tick.hpp"
#include "sim/units.hpp"
#include "sim/world.hpp"

namespace realms::game {

// Version 2: the game data use English identifiers. Version 1 files embed data with the
// old Spanish identifiers, which the current reader no longer accepts, so they are rejected
// with a clear "other format version" message instead of a parse error.
inline constexpr std::uint32_t kReplayFormatVersion = 2;

// Extensions: .rep for replays and .sav for games saved with F5,
// both with this format. Those from before the rename (.rtsrep and
// .rtssav) are still recognised: the signature is still "RTSREP", so an old file gets the
// clear version message instead of "not a replay".
inline constexpr std::string_view kReplayExtension = ".rep";
inline constexpr std::string_view kSaveExtension = ".sav";
inline constexpr std::array<std::string_view, 2> kReplayExtensions{kReplayExtension, ".rtsrep"};
inline constexpr std::array<std::string_view, 2> kSaveExtensions{kSaveExtension, ".rtssav"};

// Does the name end in one of the extensions?
inline bool has_extension(std::string_view name, std::span<const std::string_view> extensions) {
    return std::ranges::any_of(extensions, [name](std::string_view e) { return name.ends_with(e); });
}

struct ReplayCommand {
    sim::Tick issued_at = 0;  // world.tick() when it was issued (before that tick's step)
    sim::Command command;
};

struct ReplayCheckpoint {
    sim::Tick tick = 0;  // world.tick() after the step
    std::uint64_t hash = 0;
};

struct Replay {
    std::vector<DataFile> data;
    std::vector<ReplayCommand> commands;
    std::vector<ReplayCheckpoint> checkpoints;
    sim::Tick end_tick = 0;
    std::uint64_t end_hash = 0;
};

// Hash of the data files: it identifies which data the match was played with.
[[nodiscard]] std::uint64_t data_hash(std::span<const DataFile> files);

[[nodiscard]] std::vector<std::uint8_t> encode_replay(const Replay& replay);
// Rejects truncated or corrupt files (checksum or data hash) or files of
// another format version, with a message that says which case it is.
[[nodiscard]] std::expected<Replay, std::string> decode_replay(std::span<const std::uint8_t> bytes);

std::expected<void, std::string> save_replay(const std::filesystem::path& path, const Replay& replay);
std::expected<Replay, std::string> load_replay(const std::filesystem::path& path);

// Records a match in progress. Every human order goes through issue(); after_step() is
// called after each world.step().
class ReplayRecorder {
public:
    ReplayRecorder(std::vector<DataFile> data, std::int32_t checkpoint_interval_ticks);

    void issue(sim::World& world, sim::Command command);
    void after_step(const sim::World& world);
    [[nodiscard]] Replay finish(const sim::World& world) const;

private:
    Replay replay_;
    std::int32_t interval_;
};

// Plays a replay on a world created with its data: before_step() issues
// the orders recorded for the current tick; after_step() compares the hash with the
// checkpoint of that tick, if there is one.
class ReplayPlayer {
public:
    explicit ReplayPlayer(const Replay& replay) : replay_(&replay) {}

    void before_step(sim::World& world);
    void after_step(const sim::World& world);

    [[nodiscard]] bool finished(const sim::World& world) const noexcept { return world.tick() >= replay_->end_tick; }
    [[nodiscard]] bool diverged() const noexcept { return diverged_at_ != kNone; }
    [[nodiscard]] sim::Tick diverged_at() const noexcept { return diverged_at_; }
    [[nodiscard]] std::uint64_t expected_hash() const noexcept { return expected_; }
    [[nodiscard]] std::uint64_t actual_hash() const noexcept { return actual_; }
    [[nodiscard]] std::size_t checkpoints_checked() const noexcept { return next_checkpoint_; }

private:
    static constexpr sim::Tick kNone = ~sim::Tick{0};

    void compare(sim::Tick tick, std::uint64_t expected, std::uint64_t actual);

    const Replay* replay_;
    std::size_t next_command_ = 0;
    std::size_t next_checkpoint_ = 0;
    sim::Tick diverged_at_ = kNone;
    std::uint64_t expected_ = 0;
    std::uint64_t actual_ = 0;
};

struct VerifyResult {
    bool ok = false;
    sim::Tick ticks = 0;                 // ticks simulados
    std::size_t checkpoints = 0;         // checkpoints compared
    std::optional<sim::Tick> diverged_at;  // first tick with a different hash
    std::uint64_t expected_hash = 0;
    std::uint64_t actual_hash = 0;
};

// Plays the whole replay without a window. It stops at the first divergence.
[[nodiscard]] VerifyResult verify_replay(const Replay& replay, const sim::WorldParams& params);

// Saved games (.sav): they are the replay up to the moment of saving. Loading
// is replaying it at full speed on world (just created with its data) while
// recording its orders again in recorder, which keeps recording from there. Being deterministic,
// it reaches exactly the same state: this is checked with the final hash.
std::expected<void, std::string> resume_saved_game(const Replay& save, sim::World& world, ReplayRecorder& recorder);

}  // namespace realms::game
