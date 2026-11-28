#pragma once

// Networked match by lockstep (E1). No machine sends the state: they all simulate the
// same with the same orders, and the simulation is deterministic.
//
// - Time is split into turns of turn_ticks ticks. The orders a player gives
//   while their world is in turn t run at the start of turn
//   t + input_delay_turns, the same tick on every machine.
// - At the start of turn t, each player sends their message for turn t + delay (their
//   orders, perhaps none). A turn only starts when everyone's have arrived; the
//   first input_delay_turns turns carry nobody's orders.
// - Star: the guests only talk to the host, which forwards to everyone what it
//   receives. TCP keeps the order of each connection.
// - Every hash_every_turns turns the message carries the state hash of the tick in which it is
//   sent; comparing it with one's own detects the desynchronisation and its tick.
// - At the end, each one sends their final tick and hash; they are compared the same way.
//
// Messages (net::Connection frames, first byte = type):
//   Hello      guest -> host          u32 protocol version, u64 hash of the data
//   Welcome    host -> guest          u8 seat in the lobby, u32 turn_ticks,
//                                     u32 input_delay_turns, u32 hash_every_turns, u32 end tick
//   Reject     host -> guest          str reason
//   Lobby      host -> everyone       u8 players connected (host included)
//   Start      host -> each one       u8 their player, u8 players, u8 takeover profile,
//                                     str match settings (TOML of config/match.toml)
//   Turn       everyone               u32 turn, u8 player, u32 tick of the hash (or ~0), u64 hash,
//                                     u32 n + n orders (game/wire)
//   End        everyone               u8 player, u32 tick, u64 hash
//   Chat       everyone               u8 player, str text
//   Leave      host -> everyone       u8 player, u32 first turn without them
//
// Leaving (E2): if a guest disconnects during a match, the host sets the first
// turn from which it received nothing of theirs (nobody can have run it yet, because it
// was missing). From that turn their orders are empty and, on starting it, everyone issues the
// same AiTakeover order: the AI takes over their side. If the host drops, the match ends.

#include <chrono>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "net/socket.hpp"
#include "sim/rng.hpp"
#include "sim/tick.hpp"
#include "sim/units.hpp"
#include "sim/world.hpp"

namespace realms::game {

inline constexpr std::uint32_t kLockstepProtocolVersion = 2;

// data/config/engine.toml, section [net].
struct LockstepConfig {
    std::int32_t turn_ticks = 0;
    std::int32_t input_delay_turns = 0;
    std::int32_t hash_every_turns = 0;
    std::int32_t stall_timeout_ms = 0;    // no news from another player for this long: error
    std::int32_t lobby_timeout_ms = 0;    // wait for everyone to join
    std::int32_t connect_timeout_ms = 0;  // wait for the host to accept
    std::int32_t connect_retry_ms = 0;
    std::int32_t max_frame_bytes = 0;
    std::int32_t max_players = 0;
    std::int32_t chat_max_chars = 0;  // a longer message is cut
    std::int32_t chat_history = 0;    // lines that are kept
};

struct ChatLine {
    sim::PlayerId player = 0;
    std::string text;
};

// Test orders for networked matches without a window (CI): every every_ticks, up to
// units random own units move to a tile at most radius_tiles away. Only
// their player knows them; the others receive them over the network, so if the hashes
// match, the exchange works. data/config/engine.toml, [net.probe].
struct ProbeConfig {
    std::int32_t every_ticks = 0;
    std::int32_t units = 0;
    std::int32_t radius_tiles = 0;
};

[[nodiscard]] std::vector<sim::Command> probe_orders(const sim::Snapshot& snap, sim::PlayerId player,
                                                     const ProbeConfig& config, sim::TileCoord map_size,
                                                     sim::Xoshiro256pp& rng);

enum class LockstepState : std::uint8_t {
    Lobby,     // waiting for the others
    Running,   // in a match
    Finished,  // everyone has finished and their final hashes match
    Failed,    // connection lost, rejection, timeout or desynchronisation
};

struct Desync {
    sim::Tick tick = 0;
    sim::PlayerId player = 0;  // the player whose hash does not match ours
    std::uint64_t local = 0;
    std::uint64_t remote = 0;
};

class LockstepSession {
public:
    using Issue = std::function<void(sim::Command)>;

    // The host is player 0; the guests get 1, 2... in order of arrival.
    // With auto_start_players > 0, the match starts by itself when those players gather
    // (without settings); with 0, it is a lobby and starts when the host calls start().
    // end_tick 0: no end set.
    static std::expected<LockstepSession, std::string> host(std::uint16_t port, std::uint8_t auto_start_players,
                                                            const LockstepConfig& config, std::uint64_t data_hash,
                                                            sim::Tick end_tick);
    // It does not wait: it connects (and retries, if the host is not listening yet) within poll().
    static std::expected<LockstepSession, std::string> join(std::string_view address, std::uint16_t port,
                                                            const LockstepConfig& config, std::uint64_t data_hash);

    // Network: accepts, sends, receives and processes. Waits at most wait_ms for something to arrive.
    void poll(std::int32_t wait_ms);

    // Host in the lobby: starts with whoever is there. settings travels to everyone as it is;
    // takeover_profile is the AI profile that takes over from whoever leaves.
    void start(std::string settings, std::uint8_t takeover_profile);

    // An order of the local player: it goes out in their next turn message.
    void submit(sim::Command command);
    void send_chat(std::string_view text);

    // Before each world.step(). On starting a turn it sends its own message and, if
    // everyone's orders for it are already there, it issues them via issue (by player, in order) and
    // returns true. False: one has to wait (poll) and try again.
    bool begin_tick(const sim::World& world, const Issue& issue);

    // End of the match: sends the final tick and hash. Afterwards, poll() until
    // state() is Finished or Failed.
    void finish(const sim::World& world);

    [[nodiscard]] LockstepState state() const noexcept { return state_; }
    [[nodiscard]] const std::string& error() const noexcept { return error_; }
    [[nodiscard]] const std::optional<Desync>& desync() const noexcept { return desync_; }
    [[nodiscard]] sim::PlayerId local_player() const noexcept { return local_; }
    [[nodiscard]] std::uint8_t players() const noexcept { return players_; }
    [[nodiscard]] std::uint16_t port() const noexcept { return listener_ ? listener_->port() : 0; }
    [[nodiscard]] sim::Tick end_tick() const noexcept { return end_tick_; }
    [[nodiscard]] std::int32_t turn_ticks() const noexcept { return turn_ticks_; }
    [[nodiscard]] std::size_t hashes_compared() const noexcept { return hashes_compared_; }
    [[nodiscard]] bool is_host() const noexcept { return is_host_; }
    // Guest: still no answer from the host (connecting or retrying).
    [[nodiscard]] bool joining() const noexcept { return !is_host_ && turn_ticks_ == 0; }
    // In the lobby: players connected, host included.
    [[nodiscard]] std::uint8_t connected() const noexcept { return connected_; }
    [[nodiscard]] const std::string& settings() const noexcept { return settings_; }
    [[nodiscard]] std::uint8_t takeover_profile() const noexcept { return takeover_profile_; }
    [[nodiscard]] const std::vector<ChatLine>& chat() const noexcept { return chat_; }
    // Players who left (and the AI took over), in order.
    [[nodiscard]] std::vector<sim::PlayerId> dropped_players() const;
    // There is nothing left to send (to exit without cutting the last messages).
    [[nodiscard]] bool flushed() const;

private:
    struct Peer {
        net::Connection conn;
        sim::PlayerId player = 0;
        bool welcomed = false;
        std::optional<std::uint32_t> last_turn;  // last turn received from them
    };
    struct TurnInputs {
        std::vector<std::optional<std::vector<sim::Command>>> by_player;
    };
    struct OwnHash {
        std::uint64_t hash = 0;
        std::size_t confirmations = 0;
    };
    struct RemoteHash {
        sim::Tick tick = 0;
        sim::PlayerId player = 0;
        std::uint64_t hash = 0;
    };

    LockstepSession(const LockstepConfig& config, std::uint64_t data_hash);

    void fail(std::string reason);
    std::optional<std::string> connect_to_host();
    void accept_peers();
    void handle_host_frame(Peer& from, std::vector<std::uint8_t> frame);
    void handle_client_frame(std::vector<std::uint8_t> frame);
    bool handle_turn(std::span<const std::uint8_t> frame);
    bool handle_done(std::span<const std::uint8_t> frame);
    void relay(const Peer* except, std::span<const std::uint8_t> frame);
    void send_to_all(std::span<const std::uint8_t> frame);
    void apply_welcome(std::span<const std::uint8_t> frame);
    void apply_start(std::span<const std::uint8_t> frame);
    bool handle_chat(std::span<const std::uint8_t> frame);
    bool handle_drop(std::span<const std::uint8_t> frame);
    void drop(sim::PlayerId player, std::uint32_t from_turn);
    void send_roster();
    [[nodiscard]] bool has_input(const TurnInputs* in, sim::PlayerId player, std::uint32_t turn) const;
    [[nodiscard]] std::size_t active_remotes() const;
    void record_own_hash(sim::Tick tick, std::uint64_t hash);
    void record_remote_hash(RemoteHash remote);
    void check_hashes();
    void check_done();
    TurnInputs& inputs(std::uint32_t turn);
    void stall_check();

    LockstepConfig config_;
    std::uint64_t data_hash_ = 0;
    bool is_host_ = false;
    LockstepState state_ = LockstepState::Lobby;
    std::string error_;
    std::optional<Desync> desync_;

    std::optional<net::Listener> listener_;
    std::vector<Peer> peers_;               // host: one guest per connection
    std::optional<net::Connection> host_;  // guest: the connection to the host
    std::string join_address_;
    std::uint16_t join_port_ = 0;
    std::optional<std::chrono::steady_clock::time_point> retry_at_;

    sim::PlayerId local_ = 0;
    std::uint8_t players_ = 0;
    std::uint8_t auto_start_ = 0;
    std::uint8_t connected_ = 0;
    std::string settings_;
    std::uint8_t takeover_profile_ = 0;
    std::vector<ChatLine> chat_;
    std::vector<std::optional<std::uint32_t>> dropped_;  // per player: first turn without them
    std::int32_t turn_ticks_ = 0;
    std::int32_t delay_turns_ = 0;
    std::int32_t hash_every_ = 0;
    sim::Tick end_tick_ = 0;

    std::vector<sim::Command> local_commands_;
    std::map<std::uint32_t, TurnInputs> turns_;
    std::uint32_t next_send_turn_ = 0;  // next turn for which a message is sent
    std::uint32_t next_run_turn_ = 0;   // next turn whose orders are issued
    std::map<sim::Tick, OwnHash> own_hashes_;
    std::vector<RemoteHash> remote_hashes_;
    std::size_t hashes_compared_ = 0;

    std::optional<std::pair<sim::Tick, std::uint64_t>> own_final_;
    std::vector<std::optional<std::pair<sim::Tick, std::uint64_t>>> finals_;

    std::chrono::steady_clock::time_point created_;
    std::optional<std::chrono::steady_clock::time_point> waiting_since_;
};

}  // namespace realms::game
