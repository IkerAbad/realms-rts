// Networked matches by lockstep (E1): order codec, two sessions in the same process
// through the loopback interface, desynchronisation with its tick, rejections and timeouts.

#include <algorithm>
#include <chrono>
#include <memory>
#include <cstdint>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "game/config.hpp"
#include "game/lockstep.hpp"
#include "game/replay.hpp"
#include "game/wire.hpp"
#include "net/socket.hpp"
#include "sim/world.hpp"

using realms::game::GameData;
using realms::game::LockstepSession;
using realms::game::LockstepState;
using realms::sim::Command;
using realms::sim::CommandType;
using realms::sim::World;

namespace {

const GameData& game_data() {
    static const GameData data = [] {
        auto d = realms::game::load_game_data(REALMS_DATA_DIR);
        REQUIRE_MESSAGE(d.has_value(), (d ? std::string() : d.error()));
        return std::move(*d);
    }();
    return data;
}

constexpr std::uint16_t kAnyPort = 0;

// A player: their session, their world and the orders of others that reached them.
struct Side {
    LockstepSession session;
    World world;
    realms::sim::Xoshiro256pp rng;
    std::size_t remote_orders = 0;

    Side(LockstepSession s, const GameData& data)
        : session(std::move(s)), world(data.engine.world), rng(data.engine.world.setup.seed + 1) {}
    Side(const Side&) = delete;
    Side& operator=(const Side&) = delete;

    // One step of the game loop: test orders, network and, if possible, a tick.
    void advance(const GameData& data, std::optional<Command>& extra) {
        const auto& probe = data.engine.net.probe;
        if (world.tick() % static_cast<realms::sim::Tick>(probe.every_ticks) == 0 && last_probe != world.tick()) {
            last_probe = world.tick();
            realms::sim::Snapshot snap;
            world.write_snapshot(snap);
            for (Command& c : realms::game::probe_orders(snap, session.local_player(), probe,
                                                      {world.map().width(), world.map().height()}, rng)) {
                session.submit(std::move(c));
            }
        }
        session.poll(0);
        if (world.tick() >= session.end_tick() || session.state() != LockstepState::Running) {
            return;
        }
        const bool go = session.begin_tick(world, [this](Command c) {
            if (c.player != session.local_player()) {
                ++remote_orders;
            }
            world.issue(std::move(c));
        });
        if (go) {
            // Triggered desynchronisation: an order only this world sees.
            if (extra && extra->tick == world.tick()) {
                world.issue(*extra);
                extra.reset();
            }
            world.step();
        }
    }

    std::optional<realms::sim::Tick> last_probe;
};

std::vector<std::uint32_t> units_of(const World& w, realms::sim::PlayerId p) {
    realms::sim::Snapshot snap;
    w.write_snapshot(snap);
    std::vector<std::uint32_t> ids;
    for (const auto& e : snap.entities) {
        if (e.owner == p) {
            ids.push_back(e.id);
        }
    }
    return ids;
}

// Plays until all the sessions finish (or fail). extra is only seen by the last one.
void play(const GameData& data, const std::vector<Side*>& sides, std::optional<Command> extra = std::nullopt) {
    std::optional<Command> none;
    for (int guard = 0; guard < 1'000'000; ++guard) {
        bool all_over = true;
        for (Side* s : sides) {
            s->advance(data, s == sides.back() ? extra : none);
            if (s->session.state() == LockstepState::Running && s->world.tick() >= s->session.end_tick()) {
                s->session.finish(s->world);
            }
            all_over = all_over && (s->session.state() == LockstepState::Finished ||
                                    s->session.state() == LockstepState::Failed);
        }
        if (all_over) {
            return;
        }
    }
    FAIL("the match did not finish");
}

// Host and a guest, already in a match.
std::pair<LockstepSession, LockstepSession> connect_pair(const GameData& data, realms::sim::Tick end_tick,
                                                         const realms::game::LockstepConfig& cfg) {
    const std::uint64_t hash = realms::game::data_hash(data.files);
    auto host = LockstepSession::host(kAnyPort, 2, cfg, hash, end_tick);
    REQUIRE_MESSAGE(host.has_value(), (host ? std::string() : host.error()));
    auto guest = LockstepSession::join("127.0.0.1", host->port(), cfg, hash);
    REQUIRE_MESSAGE(guest.has_value(), (guest ? std::string() : guest.error()));
    for (int i = 0; i < 10'000 && (host->state() == LockstepState::Lobby || guest->state() == LockstepState::Lobby);
         ++i) {
        host->poll(1);
        guest->poll(1);
    }
    REQUIRE(host->state() == LockstepState::Running);
    REQUIRE(guest->state() == LockstepState::Running);
    return {std::move(*host), std::move(*guest)};
}

}  // namespace

TEST_CASE("Network: an order goes out and comes back the same from the codec") {
    Command c;
    c.tick = 1234;
    c.player = 3;
    c.type = CommandType::Attack;
    c.units = {7, 8, 9};
    c.target = {-5, 40};
    c.object = 77;
    c.kind = 2;
    realms::game::ByteWriter w;
    realms::game::write_command(w, c);
    realms::game::ByteReader r(w.out());
    Command d;
    REQUIRE(realms::game::read_command(r, d));
    CHECK(d.tick == c.tick);
    CHECK(d.player == c.player);
    CHECK(d.type == c.type);
    CHECK(d.units == c.units);
    CHECK(d.target == c.target);
    CHECK(d.object == c.object);
    CHECK(d.kind == c.kind);
    // Truncated: it fails without reading outside the buffer.
    std::vector<std::uint8_t> cut(w.out().begin(), w.out().end() - 1);
    realms::game::ByteReader rc(cut);
    CHECK_FALSE(realms::game::read_command(rc, d));
}

TEST_CASE("Network: test orders only for own units and repeatable with the same seed") {
    const GameData& data = game_data();
    const World w(data.engine.world);
    realms::sim::Snapshot snap;
    w.write_snapshot(snap);
    realms::sim::Xoshiro256pp r1(1);
    realms::sim::Xoshiro256pp r2(1);
    const realms::sim::TileCoord size{w.map().width(), w.map().height()};
    const auto a = realms::game::probe_orders(snap, 1, data.engine.net.probe, size, r1);
    const auto b = realms::game::probe_orders(snap, 1, data.engine.net.probe, size, r2);
    REQUIRE(!a.empty());
    REQUIRE(a.size() == b.size());
    const auto own = units_of(w, 1);
    for (std::size_t i = 0; i < a.size(); ++i) {
        CHECK(a[i].units == b[i].units);
        CHECK(a[i].target == b[i].target);
        CHECK(a[i].player == 1);
        CHECK(std::ranges::find(own, a[i].units.front()) != own.end());
        CHECK(a[i].target.x >= 0);
        CHECK(a[i].target.y >= 0);
        CHECK(a[i].target.x < size.x);
        CHECK(a[i].target.y < size.y);
    }
}

TEST_CASE("Network: two players over loopback end with the same hash, which is that of the replay") {
    const GameData& data = game_data();
    const auto& cfg = data.engine.net.lockstep;
    constexpr realms::sim::Tick kEnd = 300;
    auto [h, g] = connect_pair(data, kEnd, cfg);
    CHECK(h.local_player() == 0);
    CHECK(g.local_player() == 1);
    CHECK(g.end_tick() == kEnd);  // the host sets the length
    Side host(std::move(h), data);
    Side guest(std::move(g), data);
    play(data, {&host, &guest});
    REQUIRE_MESSAGE(host.session.state() == LockstepState::Finished, host.session.error());
    REQUIRE_MESSAGE(guest.session.state() == LockstepState::Finished, guest.session.error());
    CHECK(host.world.tick() == kEnd);
    CHECK(host.world.state_hash() == guest.world.state_hash());
    // Each one ran orders only the other knew: the exchange works.
    CHECK(host.remote_orders > 0);
    CHECK(guest.remote_orders > 0);
    // Hash every hash_every_turns turns, compared with the only other player.
    const auto every = static_cast<realms::sim::Tick>(cfg.turn_ticks * cfg.hash_every_turns);
    CHECK(host.session.hashes_compared() >= kEnd / every - 1);
    CHECK(guest.session.hashes_compared() >= kEnd / every - 1);
}

TEST_CASE("Network: with three players the host forwards and the three end the same") {
    const GameData& data = game_data();
    const auto& cfg = data.engine.net.lockstep;
    const std::uint64_t hash = realms::game::data_hash(data.files);
    auto h = LockstepSession::host(kAnyPort, 3, cfg, hash, 200);
    REQUIRE(h.has_value());
    auto g1 = LockstepSession::join("127.0.0.1", h->port(), cfg, hash);
    REQUIRE(g1.has_value());
    // The second guest arrives when the first one has already entered: player 1 and player 2.
    for (int i = 0; i < 1000; ++i) {
        h->poll(1);
        g1->poll(1);
    }
    auto g2 = LockstepSession::join("127.0.0.1", h->port(), cfg, hash);
    REQUIRE(g2.has_value());
    for (int i = 0; i < 10'000 && g2->state() == LockstepState::Lobby; ++i) {
        h->poll(1);
        g1->poll(1);
        g2->poll(1);
    }
    REQUIRE(g2->state() == LockstepState::Running);
    CHECK(g1->local_player() == 1);
    CHECK(g2->local_player() == 2);
    Side host(std::move(*h), data);
    Side a(std::move(*g1), data);
    Side b(std::move(*g2), data);
    play(data, {&host, &a, &b});
    for (const Side* s : {&host, &a, &b}) {
        REQUIRE_MESSAGE(s->session.state() == LockstepState::Finished, s->session.error());
        CHECK(s->world.state_hash() == host.world.state_hash());
    }
    // The guests only hear each other through the host.
    CHECK(a.remote_orders > 0);
    CHECK(b.remote_orders > 0);
}

TEST_CASE("Network: an order only one world sees is detected as a desynchronisation at the next hash") {
    const GameData& data = game_data();
    const auto& cfg = data.engine.net.lockstep;
    auto [h, g] = connect_pair(data, 400, cfg);
    Side host(std::move(h), data);
    Side guest(std::move(g), data);
    Command extra;
    extra.tick = 10;
    extra.player = 1;
    extra.type = CommandType::Move;
    extra.units = units_of(guest.world, 1);
    extra.target = {0, 0};
    play(data, {&host, &guest}, extra);
    CHECK(host.session.state() == LockstepState::Failed);
    CHECK(guest.session.state() == LockstepState::Failed);
    // At least one sees it as a desynchronisation (the other may see the cut first).
    const auto every = static_cast<realms::sim::Tick>(cfg.turn_ticks * cfg.hash_every_turns);
    const realms::sim::Tick first_hash_after = (extra.tick / every + 1) * every;
    bool seen = false;
    for (const Side* s : {&host, &guest}) {
        if (const auto& d = s->session.desync()) {
            seen = true;
            CHECK(d->tick == first_hash_after);
            CHECK(d->local != d->remote);
            CHECK(s->session.error().find("desynchronisation") != std::string::npos);
        }
    }
    CHECK(seen);
}

TEST_CASE("Network: the host rejects different data and a full match") {
    const GameData& data = game_data();
    const auto& cfg = data.engine.net.lockstep;
    const std::uint64_t hash = realms::game::data_hash(data.files);
    auto host = LockstepSession::host(kAnyPort, 2, cfg, hash, 100);
    REQUIRE(host.has_value());
    auto wrong = LockstepSession::join("127.0.0.1", host->port(), cfg, hash + 1);
    REQUIRE(wrong.has_value());
    for (int i = 0; i < 10'000 && wrong->state() == LockstepState::Lobby; ++i) {
        host->poll(1);
        wrong->poll(1);
    }
    CHECK(wrong->state() == LockstepState::Failed);
    CHECK(wrong->error().find("data") != std::string::npos);
    CHECK(host->state() == LockstepState::Lobby);  // keeps waiting for a good one

    auto good = LockstepSession::join("127.0.0.1", host->port(), cfg, hash);
    REQUIRE(good.has_value());
    for (int i = 0; i < 10'000 && good->state() == LockstepState::Lobby; ++i) {
        host->poll(1);
        good->poll(1);
    }
    CHECK(good->state() == LockstepState::Running);
    CHECK(host->state() == LockstepState::Running);
}

TEST_CASE("Network: with no news from the other player, the match fails when the timeout runs out") {
    const GameData& data = game_data();
    auto cfg = data.engine.net.lockstep;
    cfg.stall_timeout_ms = 50;
    auto [h, g] = connect_pair(data, 1000, cfg);
    Side host(std::move(h), data);  // guest g stays silent
    std::optional<Command> none;
    const auto start = std::chrono::steady_clock::now();
    while (host.session.state() == LockstepState::Running &&
           std::chrono::steady_clock::now() - start < std::chrono::seconds(10)) {
        host.advance(data, none);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(host.session.state() == LockstepState::Failed);
    CHECK(host.session.error().find("players 1") != std::string::npos);
    // It stopped right where the orders were missing: the first turns are empty.
    CHECK(host.world.tick() == static_cast<realms::sim::Tick>(cfg.turn_ticks * cfg.input_delay_turns));
    CHECK(g.state() == LockstepState::Running);
}

TEST_CASE("Network: in the lobby, the host starts when they want and the settings reach everyone") {
    const GameData& data = game_data();
    const auto& cfg = data.engine.net.lockstep;
    const std::uint64_t hash = realms::game::data_hash(data.files);
    auto host = LockstepSession::host(kAnyPort, 0, cfg, hash, 0);
    REQUIRE(host.has_value());
    auto guest = LockstepSession::join("127.0.0.1", host->port(), cfg, hash);
    REQUIRE(guest.has_value());
    for (int i = 0; i < 10'000 && guest->connected() < 2; ++i) {
        host->poll(1);
        guest->poll(1);
    }
    CHECK(host->connected() == 2);
    CHECK(guest->connected() == 2);
    // Without start() it does not begin, however long one waits.
    for (int i = 0; i < 50; ++i) {
        host->poll(1);
        guest->poll(1);
    }
    CHECK(host->state() == LockstepState::Lobby);
    CHECK(guest->state() == LockstepState::Lobby);
    // Chat in the lobby, in both directions.
    guest->send_chat("hello");
    host->send_chat("hi there");
    host->start("seed = 7\n", 2);
    for (int i = 0; i < 10'000 && guest->state() == LockstepState::Lobby; ++i) {
        host->poll(1);
        guest->poll(1);
    }
    REQUIRE(guest->state() == LockstepState::Running);
    for (int i = 0; i < 100; ++i) {
        host->poll(1);
        guest->poll(1);
    }
    CHECK(host->players() == 2);
    CHECK(guest->local_player() == 1);
    CHECK(guest->settings() == "seed = 7\n");
    CHECK(guest->takeover_profile() == 2);
    for (const LockstepSession* s : {&*host, &*guest}) {
        REQUIRE(s->chat().size() == 2);
        CHECK(s->chat()[0].text != s->chat()[1].text);
    }
    CHECK(host->chat()[0].text == "hi there");  // one's own, at once
    CHECK(host->chat()[1].player == 1);
    CHECK(host->chat()[1].text == "hello");
}

TEST_CASE("Network: the chat is cut at the maximum without splitting a character") {
    const GameData& data = game_data();
    auto cfg = data.engine.net.lockstep;
    cfg.chat_max_chars = 5;
    const std::uint64_t hash = realms::game::data_hash(data.files);
    auto host = LockstepSession::host(kAnyPort, 0, cfg, hash, 0);
    REQUIRE(host.has_value());
    host->send_chat("abcdöe");  // the ö takes bytes 4 and 5
    REQUIRE(host->chat().size() == 1);
    CHECK(host->chat()[0].text == "abcd");
}

TEST_CASE("Network: if a guest leaves, the AI takes over their side at the same tick everywhere") {
    realms::game::MatchSettings ms;
    ms.rival = game_data().engine.ai_profile_names.front();
    ms.seats = {"human", "human", "human"};
    const auto three = realms::game::with_match_settings(game_data(), ms);
    REQUIRE(three.has_value());
    const GameData& data = *three;
    const auto& cfg = data.engine.net.lockstep;
    const std::uint64_t hash = realms::game::data_hash(data.files);
    constexpr realms::sim::Tick kEnd = 300;
    auto h = LockstepSession::host(kAnyPort, 3, cfg, hash, kEnd);
    REQUIRE(h.has_value());
    auto g1 = LockstepSession::join("127.0.0.1", h->port(), cfg, hash);
    REQUIRE(g1.has_value());
    for (int i = 0; i < 1000; ++i) {
        h->poll(1);
        g1->poll(1);
    }
    auto g2 = LockstepSession::join("127.0.0.1", h->port(), cfg, hash);
    REQUIRE(g2.has_value());
    for (int i = 0; i < 10'000 && g2->state() == LockstepState::Lobby; ++i) {
        h->poll(1);
        g1->poll(1);
        g2->poll(1);
    }
    REQUIRE(g2->state() == LockstepState::Running);
    Side host(std::move(*h), data);
    Side a(std::move(*g1), data);
    auto b = std::make_unique<Side>(std::move(*g2), data);
    const realms::sim::PlayerId gone = b->session.local_player();
    std::optional<Command> none;
    // The three play for a while and player 2 leaves (their session is destroyed: it closes).
    for (int guard = 0; guard < 100'000 && b->world.tick() < 100; ++guard) {
        host.advance(data, none);
        a.advance(data, none);
        b->advance(data, none);
    }
    const realms::sim::Tick left_at = b->world.tick();
    b.reset();
    play(data, {&host, &a});
    REQUIRE_MESSAGE(host.session.state() == LockstepState::Finished, host.session.error());
    REQUIRE_MESSAGE(a.session.state() == LockstepState::Finished, a.session.error());
    CHECK(host.world.state_hash() == a.world.state_hash());
    CHECK(host.world.tick() == kEnd);
    for (const Side* s : {&host, &a}) {
        CHECK(s->session.dropped_players() == std::vector<realms::sim::PlayerId>{gone});
        const auto& seats = s->world.ai().players();
        CHECK(std::ranges::any_of(seats, [&](const auto& p) { return p.player == gone; }));
        REQUIRE_FALSE(s->session.chat().empty());
        CHECK(s->session.chat().back().player == gone);
    }
    CHECK(left_at >= 100);
}

TEST_CASE("Network: settings with seats create a four-player match, with AI where asked") {
    const GameData& base = game_data();
    CHECK(base.engine.world.setup.starts.size() == 2);  // without settings, the usual one
    CHECK(base.engine.seat_starts.size() == 4);
    realms::game::MatchSettings s;
    s.seed = 5;
    s.rival = base.engine.ai_profile_names.front();
    s.seats = {"human", "human", "ai", "ai"};
    const auto data = realms::game::with_match_settings(base, s);
    REQUIRE_MESSAGE(data.has_value(), (data ? std::string() : data.error()));
    CHECK(data->engine.world.setup.starts.size() == 4);
    CHECK(data->engine.player_colors.size() == 4);
    REQUIRE(data->engine.world.ai_players.size() == 2);
    CHECK(data->engine.world.ai_players[0].player == 2);
    CHECK(data->engine.world.ai_players[1].player == 3);
    const World w(data->engine.world);
    realms::sim::Snapshot snap;
    w.write_snapshot(snap);
    CHECK(snap.players.size() == 4);
    for (realms::sim::PlayerId p = 0; p < 4; ++p) {
        CHECK_FALSE(units_of(w, p).empty());
    }
    s.seats = {"human"};
    CHECK_FALSE(realms::game::with_match_settings(base, s).has_value());
    s.seats = {"human", "nobody"};
    CHECK_FALSE(realms::game::with_match_settings(base, s).has_value());
}

TEST_CASE("Network: the takeover order passes a player to the AI only once") {
    const GameData& data = game_data();
    World w(data.engine.world);
    const auto before = w.ai().players().size();
    Command c;
    c.player = 0;
    c.type = CommandType::AiTakeover;
    c.kind = 0;
    w.issue(c);
    w.issue(c);
    Command bad = c;
    bad.player = 9;  // does not exist
    w.issue(bad);
    w.step();
    CHECK(w.ai().players().size() == before + 1);
}

TEST_CASE("Network: joining does not wait; if the host is not listening yet it retries, and if it does not appear it warns") {
    const GameData& data = game_data();
    auto cfg = data.engine.net.lockstep;
    const std::uint64_t hash = realms::game::data_hash(data.files);
    // A free port: it is opened and closed.
    std::uint16_t port = 0;
    {
        auto probe = realms::net::Listener::listen(0);
        REQUIRE(probe.has_value());
        port = probe->port();
    }
    const auto t0 = std::chrono::steady_clock::now();
    auto guest = LockstepSession::join("127.0.0.1", port, cfg, hash);
    REQUIRE(guest.has_value());
    CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(1));  // does not block
    CHECK(guest->joining());
    // Several failed attempts (nobody listening) without giving the match up as lost.
    for (int i = 0; i < 20; ++i) {
        guest->poll(cfg.connect_retry_ms / 4 + 1);
    }
    CHECK(guest->state() == LockstepState::Lobby);
    auto host = LockstepSession::host(port, 2, cfg, hash, 100);
    REQUIRE(host.has_value());
    for (int i = 0; i < 10'000 && guest->state() == LockstepState::Lobby; ++i) {
        host->poll(1);
        guest->poll(1);
    }
    CHECK(guest->state() == LockstepState::Running);
    CHECK_FALSE(guest->joining());

    // Another port on which nobody ever listens: the timeout runs out.
    std::uint16_t empty_port = 0;
    {
        auto probe = realms::net::Listener::listen(0);
        REQUIRE(probe.has_value());
        empty_port = probe->port();
    }
    cfg.connect_timeout_ms = 200;
    auto lost = LockstepSession::join("127.0.0.1", empty_port, cfg, hash);
    REQUIRE(lost.has_value());
    for (int i = 0; i < 1000 && lost->state() == LockstepState::Lobby; ++i) {
        lost->poll(5);
    }
    CHECK(lost->state() == LockstepState::Failed);
}
