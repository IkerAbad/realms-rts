#include "game/app.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <csignal>
#include <filesystem>
#include <format>
#include <fstream>
#include <future>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>
#include <imgui.h>
#include <spdlog/spdlog.h>

#include "game/camera_control.hpp"
#include "game/i18n.hpp"
#include "game/options.hpp"
#include "game/campaign.hpp"
#include "game/crash_report.hpp"
#include "game/alerts.hpp"
#include "game/fixed_step.hpp"
#include "game/lockstep.hpp"
#include "game/scenario.hpp"
#include "game/sound_director.hpp"
#include "game/minimap.hpp"
#include "game/replay.hpp"
#include "game/selection.hpp"
#include "platform/audio.hpp"
#include "platform/profile.hpp"
#include "platform/window.hpp"
#include "render/projection.hpp"
#include "render/renderer.hpp"
#include "sim/world.hpp"

namespace realms::game {

namespace {

constexpr std::int64_t kNsPerSecond = 1'000'000'000;
constexpr std::int64_t kTickNs = kNsPerSecond / sim::kTicksPerSecond;
static_assert(kTickNs * sim::kTicksPerSecond == kNsPerSecond, "the tick must last a whole number of ns");

constexpr double kNsPerMs = 1'000'000.0;
constexpr float kNsPerSecondF = 1'000'000'000.0f;
// Weight of the exponential moving average of the per-frame costs: ~20 effective samples.
constexpr double kSmoothing = 0.05;
// A frame longer than 100 ms (debugger, window drag) must not teleport the camera.
constexpr float kMaxCameraDtS = 0.1f;
// Spacing of the debug panels from the edge of the window.
constexpr float kPanelMarginPx = 10.0f;
constexpr ImVec4 kWarnColor{1.0f, 0.45f, 0.35f, 1.0f};  // alerts: hunger, no ammunition
constexpr std::uint8_t kOpaque = 255;
// Human player of this machine. On a LAN (M8) the lobby will assign it.
constexpr sim::PlayerId kLocalPlayer = 0;
constexpr std::int32_t kPercent = 100;
constexpr std::int32_t kPermille = 1000;
// Scenario editor (F3): maximum brush and folder of the scenarios (next to the executable).
constexpr int kMaxBrush = 8;
constexpr std::string_view kScenarioDir = "scenarios";

// Keys in use (F5), as SDL codes, in KeyAction order. Until the player's options
// are read, the usual ones (the same as data/options.toml).
std::array<std::int32_t, kKeyActionCount>& key_codes() {
    static std::array<std::int32_t, kKeyActionCount> codes{
        SDL_SCANCODE_LEFT,  SDL_SCANCODE_RIGHT, SDL_SCANCODE_UP,  SDL_SCANCODE_DOWN, SDL_SCANCODE_A,
        SDL_SCANCODE_D,     SDL_SCANCODE_W,     SDL_SCANCODE_S,   SDL_SCANCODE_SPACE, SDL_SCANCODE_F5,
        SDL_SCANCODE_F10,   SDL_SCANCODE_F1,    SDL_SCANCODE_F2,
    };
    return codes;
}

bool is_key(SDL_Scancode code, KeyAction a) {
    return static_cast<std::int32_t>(code) == key_codes()[static_cast<std::size_t>(a)];
}

// Display name of an action's key ("F10").
std::string key_label(KeyAction a) {
    return platform::scancode_name(key_codes()[static_cast<std::size_t>(a)]);
}

render::Rgba opaque(const std::array<std::uint8_t, 3>& rgb) noexcept {
    return {rgb[0], rgb[1], rgb[2], kOpaque};
}

render::Rgba shaded(render::Rgba c, std::int32_t percent) noexcept {
    for (std::size_t i = 0; i < 3; ++i) {
        c[i] = static_cast<std::uint8_t>(c[i] * percent / kPercent);
    }
    return c;
}

// "wood 30, stone 100"
std::string cost_text(const sim::Stock& cost) {
    std::string out;
    for (std::size_t r = 0; r < sim::kResourceCount; ++r) {
        if (cost[r] > 0) {
            out += std::format("{}{} {}", out.empty() ? "" : ", ", T(resource_key(static_cast<sim::Resource>(r)).data()), cost[r]);
        }
    }
    return out.empty() ? T("free") : out;
}

bool affordable(const sim::Stock& stock, const sim::Stock& cost) noexcept {
    for (std::size_t r = 0; r < sim::kResourceCount; ++r) {
        if (stock[r] < cost[r]) {
            return false;
        }
    }
    return true;
}

const char* task_name(sim::WorkerTask t) noexcept {
    switch (t) {
        case sim::WorkerTask::Idle:
            return T("idle");
        case sim::WorkerTask::Gather:
            return T("gathering");
        case sim::WorkerTask::Deliver:
            return T("carrying to the store");
        case sim::WorkerTask::Build:
            return T("building");
        case sim::WorkerTask::Demolish:
            return T("dismantling");
        case sim::WorkerTask::Nurse:
            return T("nursing");
    }
    return "?";
}

using SteadyClock = std::chrono::steady_clock;

double elapsed_ms(SteadyClock::time_point since) {
    return std::chrono::duration<double, std::milli>(SteadyClock::now() - since).count();
}

float fixed_to_float(sim::Fixed v) noexcept {
    return static_cast<float>(v.raw()) / static_cast<float>(sim::Fixed::kOneRaw);
}

void print_usage() {
    spdlog::info("Usage: realms [--data <folder>] [--frames <N>] | [--headless --ticks <N> [--record <file>]]");
    spdlog::info("     realms --replay <file> [--frames <N>] | --verify-replay <file>");
    spdlog::info("     realms --load <game.sav> [--frames <N>]  (F5 saves during the match)");
    spdlog::info("     realms --headless --ticks <N> --host <port> [--players <N>] [--record <file>]");
    spdlog::info("     realms --headless --join <address>:<port> [--record <file>]");
    spdlog::info("     [--report-dir <folder>]  error reports (by default, reports/ next to the executable)");
}


bool parse_count(std::string_view value, std::int64_t& out) {
    const auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), out);
    return ec == std::errc{} && end == value.data() + value.size() && out >= 0;
}

// "host:port" (the port after the last ':').
bool parse_address(std::string_view value, std::string& host, std::uint16_t& port) {
    const auto colon = value.rfind(':');
    if (colon == std::string_view::npos || colon == 0) {
        return false;
    }
    std::int64_t p = 0;
    if (!parse_count(value.substr(colon + 1), p) || p == 0 || p > std::numeric_limits<std::uint16_t>::max()) {
        return false;
    }
    host = value.substr(0, colon);
    port = static_cast<std::uint16_t>(p);
    return true;
}

// Units of a player in creation order (that of the snapshot).
std::vector<std::uint32_t> player_units(const sim::Snapshot& snap, sim::PlayerId player) {
    std::vector<std::uint32_t> ids;
    for (const sim::SnapshotEntity& e : snap.entities) {
        if (e.owner == player) {
            ids.push_back(e.id);
        }
    }
    return ids;
}

const sim::SnapshotObject* first_building(const sim::Snapshot& snap, sim::PlayerId player,
                                          std::optional<sim::BuildingTypeId> type) {
    for (const sim::SnapshotObject& o : snap.objects) {
        if (o.kind == sim::ObjectKind::Building && o.owner == player && (!type || o.type == *type)) {
            return &o;
        }
    }
    return nullptr;
}

sim::TileCoord clamp_to(const sim::SnapshotObject& o, sim::TileCoord c) {
    return {std::clamp(c.x, o.origin.x, o.origin.x + o.size - 1), std::clamp(c.y, o.origin.y, o.origin.y + o.size - 1)};
}

// Script resolution in integers (no floating point): the CI hash depends on
// which node and which site are chosen, and it must match across compilers.
std::optional<std::uint32_t> nearest_node(const GameData& data, const sim::Snapshot& snap,
                                          std::span<const std::uint32_t> units, sim::Resource kind) {
    std::int64_t sx = 0;
    std::int64_t sy = 0;
    std::int64_t n = 0;
    for (const sim::SnapshotEntity& e : snap.entities) {
        if (std::ranges::find(units, e.id) != units.end()) {
            sx += e.pos.x.floor_to_int();
            sy += e.pos.y.floor_to_int();
            ++n;
        }
    }
    if (n == 0) {
        return std::nullopt;
    }
    const sim::TileCoord from{static_cast<std::int32_t>(sx / n), static_cast<std::int32_t>(sy / n)};
    std::optional<std::uint32_t> best;
    std::int32_t best_d = std::numeric_limits<std::int32_t>::max();
    for (const sim::SnapshotObject& o : snap.objects) {
        if (o.kind != sim::ObjectKind::Resource || data.nodes.types[o.type].type.kind != kind) {
            continue;
        }
        const std::int32_t d = sim::octile_distance(from, clamp_to(o, from));
        if (d < best_d) {
            best_d = d;
            best = o.id;
        }
    }
    return best;
}

std::optional<sim::TileCoord> build_site(const GameData& data, const sim::World& world, const sim::Snapshot& snap,
                                         sim::PlayerId player, sim::BuildingTypeId type) {
    const sim::SnapshotObject* home = first_building(snap, player, std::nullopt);
    if (home == nullptr) {
        return std::nullopt;
    }
    const std::int32_t size = data.buildings.types[type].type.size;
    const Scenario& sc = data.headless_scenario;
    // Rings of origins around the reference footprint, with gap free tiles.
    for (std::int32_t r = sc.build_gap_tiles + size; r <= sc.build_search_radius_tiles; ++r) {
        const std::int32_t x0 = home->origin.x - r;
        const std::int32_t y0 = home->origin.y - r;
        const std::int32_t x1 = home->origin.x + home->size - 1 + r;
        const std::int32_t y1 = home->origin.y + home->size - 1 + r;
        for (std::int32_t y = y0; y <= y1; ++y) {
            for (std::int32_t x = x0; x <= x1; ++x) {
                const bool on_ring = x == x0 || x == x1 || y == y0 || y == y1;
                if (on_ring && world.can_place(type, {x, y})) {
                    return sim::TileCoord{x, y};
                }
            }
        }
    }
    return std::nullopt;
}

// Converts the script orders into simulation orders, resolved against the
// initial state of the world, and hands them to issue.
template <typename Issue>
void issue_scenario(const GameData& data, sim::World& world, Issue&& issue) {
    sim::Snapshot snap;
    world.write_snapshot(snap);
    for (const ScenarioOrder& o : data.headless_scenario.orders) {
        sim::Command c;
        c.tick = o.tick;
        c.player = o.player;
        const auto ids = player_units(snap, o.player);
        const auto first = std::min(ids.size(), static_cast<std::size_t>(o.first));
        const auto last = std::min(ids.size(), static_cast<std::size_t>(o.first) + static_cast<std::size_t>(o.count));
        c.units.assign(ids.begin() + static_cast<std::ptrdiff_t>(first), ids.begin() + static_cast<std::ptrdiff_t>(last));
        switch (o.action) {
            case ScenarioAction::Move:
                c.type = sim::CommandType::Move;
                c.target = o.target;
                break;
            case ScenarioAction::Gather: {
                const auto node = nearest_node(data, snap, c.units, o.resource);
                if (!node) {
                    spdlog::warn("script: there are no {} nodes for player {}", resource_key(o.resource), o.player);
                    continue;
                }
                c.type = sim::CommandType::Gather;
                c.object = *node;
                break;
            }
            case ScenarioAction::Build: {
                const auto site = build_site(data, world, snap, o.player, o.building);
                if (!site) {
                    spdlog::warn("script: no room for {} of player {}", data.buildings.types[o.building].name,
                                 o.player);
                    continue;
                }
                c.type = sim::CommandType::Place;
                c.kind = o.building;
                c.target = *site;
                break;
            }
            case ScenarioAction::Train: {
                const sim::SnapshotObject* b = first_building(snap, o.player, o.building);
                if (b == nullptr) {
                    spdlog::warn("script: player {} has no {}", o.player, data.buildings.types[o.building].name);
                    continue;
                }
                c.type = sim::CommandType::Train;
                c.object = b->id;
                c.kind = o.unit;
                c.units.clear();
                for (std::int32_t i = 0; i < o.count; ++i) {
                    issue(c);
                }
                continue;
            }
        }
        issue(std::move(c));
    }
}

// replays/match-2026-09-25_18-30-05.rep, with the local start time (UTC if the
// system has no time zone).
std::string time_stamp() {
    const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
    try {
        return std::format("{:%Y-%m-%d_%H-%M-%S}", std::chrono::zoned_time{std::chrono::current_zone(), now});
    } catch (const std::exception&) {
        return std::format("{:%Y-%m-%d_%H-%M-%S}Z", now);
    }
}

std::filesystem::path auto_replay_path(const GameData& data) {
    return std::filesystem::path(platform::executable_dir()) / data.engine.replay.directory /
           std::format("match-{}{}", time_stamp(), kReplayExtension);
}

// Game saved with F5: saved-<date>.sav next to the replays.
std::filesystem::path save_game_path(const GameData& data) {
    return std::filesystem::path(platform::executable_dir()) / data.engine.replay.directory /
           std::format("saved-{}{}", time_stamp(), kSaveExtension);
}

// Metrics of the debug panel.
struct FrameStats {
    double frame_ms = 0.0;
    double sim_ms_per_tick = 0.0;  // moving average
    double scene_ms = 0.0;         // moving average: translating the scene into sprites (pure CPU)
    double submit_ms = 0.0;        // moving average: upload, record and present (includes waiting for vsync)
    std::int32_t ticks_this_frame = 0;
    std::int64_t dropped_ticks_total = 0;
    double alpha = 0.0;
    std::uint64_t state_hash = 0;
    render::SceneStats scene;
};

// Window sound (F2): the mixer with everything synthesised and the platform's
// output. It only exists if there is an audio device.
struct AudioSystem {
    audio::Mixer mixer;
    audio::Bank bank;
    platform::AudioOut out;
    const audio::SoundSpec* spec;
    // The music is composed on another thread (about 300 ms): the effects already play meanwhile.
    std::future<std::vector<std::vector<float>>> music_ready;
    std::int32_t wanted_piece = -1;

    AudioSystem(const audio::SoundSpec& s, platform::AudioOut o)
        : mixer(s.config.max_voices), bank(s, mixer, false), out(std::move(o)), spec(&s),
          music_ready(std::async(std::launch::async, [&s] { return audio::Bank::compose_music(s); })) {
        constexpr float kPercentF = 100.0f;
        mixer.set_gains(static_cast<float>(s.config.master_percent) / kPercentF,
                        static_cast<float>(s.config.effects_percent) / kPercentF,
                        static_cast<float>(s.config.music_percent) / kPercentF);
    }
    void pump() {
        if (music_ready.valid() &&
            music_ready.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            bank.add_music(mixer, music_ready.get());
            const std::int32_t piece = wanted_piece;
            wanted_piece = -2;  // force the change now that there are tracks
            music(piece);
        }
        out.pump(mixer);
    }
    void music(std::int32_t piece) {
        if (piece == wanted_piece) {
            return;
        }
        wanted_piece = piece;
        constexpr std::int32_t kMsPerS = 1000;
        mixer.set_music(bank.piece(piece), spec->config.sample_rate / kMsPerS * spec->config.fade_ms);
    }
    // Ambience (F2): the volume of each loop (wind, water, birds, night); zeros silence them.
    void ambient(const std::array<float, audio::kAmbientCount>& volume) {
        const audio::AmbientSounds& a = spec->ambient;
        const std::array<std::int32_t, audio::kAmbientCount> recipes{a.wind, a.water, a.birds, a.night};
        for (std::size_t i = 0; i < recipes.size(); ++i) {
            mixer.set_ambient(i, bank.sound(recipes[i]), volume[i]);
        }
    }
};

// Chat log and the line to type in (lobby and networked match).
void draw_chat(LockstepSession& net, const GameData& data, std::string& input) {
    const float input_h = ImGui::GetFrameHeightWithSpacing();
    ImGui::BeginChild("lineas", {0.0f, -input_h});
    for (const ChatLine& line : net.chat()) {
        const auto& c = line.player < data.engine.seat_colors.size() ? data.engine.seat_colors[line.player]
                                                                       : std::array<std::uint8_t, 3>{kOpaque, kOpaque,
                                                                                                     kOpaque};
        ImGui::TextColored({static_cast<float>(c[0]) / kOpaque, static_cast<float>(c[1]) / kOpaque,
                            static_cast<float>(c[2]) / kOpaque, 1.0f},
                           T("Player %u%s:"), static_cast<unsigned>(line.player),
                           line.player == net.local_player() ? T(" (you)") : "");
        ImGui::SameLine();
        ImGui::TextWrapped("%s", line.text.c_str());
    }
    if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY()) {
        ImGui::SetScrollHereY(1.0f);  // stuck to the end unless scrolled up to read
    }
    ImGui::EndChild();
    input.resize(static_cast<std::size_t>(data.engine.net.lockstep.chat_max_chars) + 1, '\0');
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputText("##chat", input.data(), input.size(), ImGuiInputTextFlags_EnterReturnsTrue)) {
        net.send_chat(input.c_str());
        std::fill(input.begin(), input.end(), '\0');
        ImGui::SetKeyboardFocusHere(-1);
    }
}

class WindowedGame {
public:
    // With replay, it plays that replay (no orders); without it, a new match that
    // records itself.
    WindowedGame(const GameData& data, platform::Window& window, render::Renderer& renderer, const Replay* replay,
                 const Replay* resume, LockstepSession* net = nullptr, AudioSystem* audio = nullptr,
                 ScenarioDoc* editor = nullptr)
        : data_(data),
          editor_(editor),
          net_(net),
          audio_(audio),
          local_(net != nullptr ? net->local_player() : kLocalPlayer),
          window_(window),
          renderer_(renderer),
          world_(std::make_unique<sim::World>(data.engine.world)),
          proj_(data.engine.view),
          // At speed xN, N times more ticks fit per frame.
          clock_({kTickNs, data.engine.loop.max_ticks_per_frame *
                               (replay != nullptr ? data.engine.replay.speeds.back() : 1)}),
          selection_(data.engine.selection) {
        view_player_ = local_;
        if (editor_ != nullptr) {
            // Scenario editor (F3): everything in view, no simulation or in-match help.
            view_player_.reset();
            show_help_ = false;
            edit_params_ = data_.engine.world;
        }
        if (audio_ != nullptr && !data_.sound.recipes.empty()) {
            sounds_.emplace(data_.sound, data_);
        }
        // A new match of a scenario with a briefing: it is read before starting.
        briefing_open_ = editor_ == nullptr && replay == nullptr && resume == nullptr && net_ == nullptr &&
                         !data_.scenario_briefing.empty();
        if (!data_.engine.world.scenario.objectives.empty()) {
            show_help_ = false;  // with the objectives in view; F2 opens it
        }
        if (replay != nullptr) {
            player_.emplace(*replay);
            replay_end_ = replay->end_tick;
            view_player_.reset();  // in a replay everything is seen (a player's view can be chosen)
        } else {
            recorder_.emplace(data.files, data.engine.replay.checkpoint_interval_ticks);
            replay_path_ = auto_replay_path(data);
            if (editor_ == nullptr) {
                crash_guard_.emplace(*recorder_, *world_);  // G3: a crash saves this match
            }
            if (resume != nullptr) {
                // Saved game: it is replayed up to where it was saved and continues from there.
                if (auto ok = resume_saved_game(*resume, *world_, *recorder_); !ok) {
                    throw std::runtime_error(ok.error());
                }
                spdlog::info("Game loaded at tick {}", world_->tick());
            }
        }
        world_->write_snapshot(curr_);
        prev_ = curr_;
        stats_.state_hash = world_->state_hash();
        // The camera starts over the local player's first building or, without one, in the
        // centre of the map (where the test units appear).
        const sim::TileMap& map = world_->map();
        render::Vec2 center{static_cast<float>(map.width()) * 0.5f, static_cast<float>(map.height()) * 0.5f};
        for (const sim::SnapshotObject& o : curr_.objects) {
            if (o.kind == sim::ObjectKind::Building && o.owner == local_) {
                const float half = static_cast<float>(o.size) * 0.5f;
                center = {static_cast<float>(o.origin.x) + half, static_cast<float>(o.origin.y) + half};
                break;
            }
        }
        camera_.center_on(proj_.tile_to_world(center), renderer_.screen_size());
    }

    [[nodiscard]] sim::Tick tick() const noexcept { return world_->tick(); }
    // Editor: testing the scenario was requested.
    [[nodiscard]] bool play_requested() const noexcept { return play_requested_; }

    // On leaving run(): was going back to the menu requested (F10 or the end button)?
    [[nodiscard]] bool back_to_menu() const noexcept { return back_to_menu_; }
    // The local player has won (campaign: the chapter counts as passed).
    [[nodiscard]] bool won() const noexcept { return won_; }

    int run(std::int64_t max_frames) {
        std::uint64_t last_ns = platform::now_ns();
        std::int64_t frame = 0;
        for (; max_frames == 0 || frame < max_frames; ++frame) {
            REALMS_PROFILE_FRAME();
            if (!handle_events() || back_to_menu_) {
                break;
            }
            const std::uint64_t now = platform::now_ns();
            const auto frame_ns = static_cast<std::int64_t>(now - last_ns);
            last_ns = now;
            anim_time_s_ += static_cast<double>(frame_ns) / static_cast<double>(kNsPerSecond);
            if (window_.minimized()) {
                // While minimised the simulation carries on; only presenting is skipped.
                SDL_WaitEventTimeout(nullptr, static_cast<std::int32_t>(kTickNs / 1'000'000));
            }
            simulate(frame_ns);
            update_camera(frame_ns);
            if (audio_ != nullptr) {
                audio_->pump();
            }
            if (!window_.minimized()) {
                present();
            }
        }
        spdlog::info("{} frames; moving averages: scene {:.3f} ms, submit {:.3f} ms (with vsync wait), "
                     "simulation {:.3f} ms/tick; {} sprites in the last one",
                     frame, stats_.scene_ms, stats_.submit_ms, stats_.sim_ms_per_tick, renderer_.sprites_last_frame());
        if (recorder_ && world_->tick() > 0) {
            if (const auto saved = save_replay(replay_path_, recorder_->finish(*world_)); saved) {
                spdlog::info("Replay saved to {}", replay_path_.string());
            } else {
                spdlog::error("Replay: {}", saved.error());
            }
        }
        return 0;
    }

private:
    bool handle_events() {
        SDL_Event event;
        while (window_.poll_event(event)) {
            renderer_.process_event(event);
            if (window_.is_close_request(event)) {
                return false;
            }
            const bool ui_mouse = renderer_.ui_wants_mouse();
            if (editor_ != nullptr && edit_event(event, ui_mouse)) {
                continue;
            }
            switch (event.type) {
                case SDL_EVENT_MOUSE_BUTTON_DOWN:
                    if (event.button.button == SDL_BUTTON_LEFT && !ui_mouse) {
                        if (placing_) {
                            place_at({event.button.x, event.button.y});
                        } else {
                            selection_.begin_drag({event.button.x, event.button.y});
                        }
                    } else if (event.button.button == SDL_BUTTON_RIGHT && !ui_mouse) {
                        if (placing_) {
                            placing_.reset();
                        } else {
                            issue_context_order({event.button.x, event.button.y});
                        }
                    }
                    break;
                case SDL_EVENT_MOUSE_MOTION:
                    selection_.update_drag({event.motion.x, event.motion.y});
                    break;
                case SDL_EVENT_MOUSE_BUTTON_UP:
                    if (event.button.button == SDL_BUTTON_LEFT && selection_.dragging()) {
                        finish_selection({event.button.x, event.button.y}, event.button.clicks);
                    }
                    break;
                case SDL_EVENT_KEY_DOWN:
                    if (player_ && !renderer_.ui_wants_keyboard()) {
                        replay_key(event.key.scancode);
                    }
                    // Editor: Ctrl+Z undoes, Ctrl+Y (or Ctrl+Shift+Z) redoes.
                    // The modifiers, those of the event itself: the global state can lag behind.
                    if (editor_ != nullptr && !renderer_.ui_wants_keyboard() && (event.key.mod & SDL_KMOD_CTRL) != 0 &&
                        (event.key.scancode == SDL_SCANCODE_Z || event.key.scancode == SDL_SCANCODE_Y)) {
                        edit_history(event.key.scancode == SDL_SCANCODE_Z && (event.key.mod & SDL_KMOD_SHIFT) == 0);
                        break;
                    }
                    if (!player_ && !renderer_.ui_wants_keyboard()) {
                        control_group_key(event.key.scancode, (event.key.mod & SDL_KMOD_CTRL) != 0);
                        if (is_key(event.key.scancode, KeyAction::LastAlert)) {
                            jump_to_alert();
                        }
                        if (is_key(event.key.scancode, KeyAction::QuickSave)) {
                            save_game();
                        }
                    }
                    if (is_key(event.key.scancode, KeyAction::Menu)) {
                        back_to_menu_ = true;  // the match is recorded on exit
                    }
                    if (is_key(event.key.scancode, KeyAction::Debug)) {
                        show_debug_ = !show_debug_;
                    }
                    if (is_key(event.key.scancode, KeyAction::Help)) {
                        show_help_ = !show_help_;
                    }
                    if (event.key.scancode == SDL_SCANCODE_ESCAPE && !renderer_.ui_wants_keyboard()) {
                        if (placing_) {
                            placing_.reset();
                        } else {
                            selection_.clear();
                            selected_building_.reset();
                        }
                    }
                    break;
                default:
                    break;
            }
        }
        return true;
    }

    // Control groups: Ctrl + 1…9 stores the selection in that group; 1…9 recalls it
    // (only whatever is still alive).
    // ctrl: with Ctrl held according to the event itself (the global state can lag behind).
    void control_group_key(SDL_Scancode key, bool ctrl) {
        if (key < SDL_SCANCODE_1 || key > SDL_SCANCODE_9) {
            return;
        }
        const auto index = static_cast<std::size_t>(key) - static_cast<std::size_t>(SDL_SCANCODE_1);
        if (ctrl) {
            groups_[index] = selection_.selected();
            return;
        }
        std::vector<std::uint32_t> alive;
        for (const std::uint32_t id : groups_[index]) {
            const auto it = std::ranges::find(curr_.entities, id, &sim::SnapshotEntity::id);
            if (it != curr_.entities.end() && it->owner == local_) {
                alive.push_back(id);
            }
        }
        groups_[index] = alive;
        if (!alive.empty()) {
            selected_building_.reset();
            selection_.set(std::move(alive));
        }
    }

    // Player: space pauses; 1, 2, 3... choose the speed from the data list.
    void replay_key(SDL_Scancode key) {
        if (key == SDL_SCANCODE_SPACE) {
            paused_ = !paused_;
            return;
        }
        const auto index = static_cast<std::size_t>(key) - static_cast<std::size_t>(SDL_SCANCODE_1);
        if (key >= SDL_SCANCODE_1 && key <= SDL_SCANCODE_9 && index < data_.engine.replay.speeds.size()) {
            speed_index_ = index;
        }
    }

    // Every order of the player goes through here: it is recorded. In a replay they are not accepted.
    // Presentation clock in ms (animations and sound).
    [[nodiscard]] double now_ms() const noexcept {
        constexpr double kMsPerS = 1000.0;
        return anim_time_s_ * kMsPerS;
    }

    // Where a map point is seen on screen; nothing if the fog covers it.
    [[nodiscard]] std::optional<render::Vec2> locate(sim::Position p) const {
        const render::Vec2 tile{fixed_to_float(p.x), fixed_to_float(p.y)};
        if (const std::vector<std::uint8_t>* fog = view_fog(); fog != nullptr && curr_.map) {
            const sim::TileCoord t{static_cast<std::int32_t>(std::floor(tile.x)), static_cast<std::int32_t>(std::floor(tile.y))};
            if (!curr_.map->contains(t)) {
                return std::nullopt;
            }
            const auto idx = static_cast<std::size_t>(t.y) * static_cast<std::size_t>(curr_.map->width()) +
                             static_cast<std::size_t>(t.x);
            if (idx >= fog->size() || static_cast<sim::Fog>((*fog)[idx]) != sim::Fog::Visible) {
                return std::nullopt;
            }
        }
        return camera_.world_to_screen(proj_.tile_to_world(tile));
    }

    // Tool strokes: when a working figure reaches the striking pose.
    void work_sound(const sim::SnapshotEntity& se, render::Pose pose, render::Vec2 at) {
        const auto prev = last_pose_.find(se.id);
        const bool struck = pose == render::Pose::Strike && (prev == last_pose_.end() || prev->second != pose);
        last_pose_[se.id] = pose;
        if (!struck || !sounds_ || se.has_target) {
            return;
        }
        if (se.task == sim::WorkerTask::Build || se.task == sim::WorkerTask::Demolish) {
            sounds_->on_work(WorkSound::Build, at, renderer_.screen_size(), now_ms());
        } else if (se.task == sim::WorkerTask::Gather && se.carry_kind == sim::Resource::Wood) {
            sounds_->on_work(WorkSound::Chop, at, renderer_.screen_size(), now_ms());
        } else if (se.task == sim::WorkerTask::Gather && se.carry_kind != sim::Resource::Food) {
            sounds_->on_work(WorkSound::Mine, at, renderer_.screen_size(), now_ms());
        }
    }

    // What the sound director decided in this frame, to the mixer.
    void flush_sounds() {
        if (!sounds_ || audio_ == nullptr) {
            return;
        }
        std::vector<render::Vec2> burning;
        const render::Vec2 screen = renderer_.screen_size();
        for (const render::SceneObject& o : objects_) {
            if (o.fire_permille > 0) {
                const auto n = static_cast<float>(o.size);
                const render::Vec2 at = camera_.world_to_screen(proj_.tile_to_world(
                    {static_cast<float>(o.origin.x) + n * 0.5f, static_cast<float>(o.origin.y) + n * 0.5f}));
                if (at.x >= 0.0f && at.y >= 0.0f && at.x <= screen.x && at.y <= screen.y) {
                    burning.push_back(at);
                }
            }
        }
        sounds_->on_fires(burning, screen, now_ms());
        for (const audio::SoundCue& c : sounds_->take()) {
            audio_->bank.play(audio_->mixer, c);
        }
        audio_->music(sounds_->music(now_ms()));
        sounds_->on_view(ambient_view(screen), now_ms());
        audio_->ambient(sounds_->ambient());
    }

    // What is in view, for the ambience: explored tiles on screen, how many are water or
    // forest, and the trees in view (a copse in the grassland also brings birds).
    [[nodiscard]] AmbientView ambient_view(render::Vec2 screen) const {
        AmbientView view;
        view.daylight_percent = curr_.daylight_percent;
        if (!curr_.map) {
            return view;
        }
        const sim::TileMap& map = *curr_.map;
        render::for_each_visible_tile(proj_, camera_, screen, map.width(), map.height(),
                                      [&](std::int32_t x, std::int32_t y) {
                                          const sim::TileCoord t{x, y};
                                          if (!tile_explored(t)) {
                                              return;
                                          }
                                          ++view.tiles;
                                          view.water += sounds_->water_terrain(map.terrain(t)) ? 1 : 0;
                                          view.forest += sounds_->forest_terrain(map.terrain(t)) ? 1 : 0;
                                      });
        for (const render::SceneObject& o : objects_) {
            if (o.art != render::SceneObject::Art::Node || o.art_type < 0 ||
                static_cast<std::size_t>(o.art_type) >= data_.art.nodes.size() ||
                data_.art.nodes[static_cast<std::size_t>(o.art_type)].shape != render::NodeShape::Tree ||
                sounds_->forest_terrain(map.terrain(o.origin)) || !tile_explored(o.origin)) {
                continue;
            }
            const render::Vec2 at = camera_.world_to_screen(proj_.tile_to_world(
                {static_cast<float>(o.origin.x) + 0.5f, static_cast<float>(o.origin.y) + 0.5f}));
            if (at.x >= 0.0f && at.y >= 0.0f && at.x <= screen.x && at.y <= screen.y) {
                ++view.forest;
            }
        }
        view.forest = std::min(view.forest, view.tiles);
        return view;
    }

    void issue(sim::Command c) {
        if (sounds_ && !player_) {
            sounds_->on_order(now_ms());
        }
        if (net_ != nullptr) {
            net_->submit(std::move(c));  // it goes out over the network and is recorded when executed
        } else if (recorder_) {
            recorder_->issue(*world_, std::move(c));
        }
    }

    [[nodiscard]] sim::TileCoord tile_at(render::Vec2 screen_pos) const {
        const render::Vec2 tile = proj_.world_to_tile(camera_.screen_to_world(screen_pos));
        return {static_cast<std::int32_t>(std::floor(tile.x)), static_cast<std::int32_t>(std::floor(tile.y))};
    }

    [[nodiscard]] const sim::SnapshotObject* find_object(std::uint32_t id) const {
        const auto it = std::ranges::find(curr_.objects, id, &sim::SnapshotObject::id);
        return it == curr_.objects.end() ? nullptr : &*it;
    }

    // What the watching player knows is on the tile: the object if they see it (or, if
    // it is a resource, if the tile is explored) or, otherwise, the remembered building.
    [[nodiscard]] const sim::SnapshotObject* object_under(sim::TileCoord tile) const {
        const auto id = world_->object_at(tile);
        const sim::SnapshotObject* o = id ? find_object(*id) : nullptr;
        if (o != nullptr && shows_object(*o)) {
            return o;
        }
        for (const sim::SnapshotObject& r : remembered_objects_) {
            if (tile.x >= r.origin.x && tile.y >= r.origin.y && tile.x < r.origin.x + r.size &&
                tile.y < r.origin.y + r.size) {
                return &r;
            }
        }
        return nullptr;
    }

    // --- Fog of war: what the watching player sees (in replays, it is chosen) ---

    [[nodiscard]] const std::vector<std::uint8_t>* view_fog() const {
        if (!view_player_ || *view_player_ >= curr_.fog.size() || !curr_.fog[*view_player_]) {
            return nullptr;
        }
        return curr_.fog[*view_player_].get();
    }

    [[nodiscard]] bool tile_explored(sim::TileCoord t) const {
        const std::vector<std::uint8_t>* fog = view_fog();
        if (fog == nullptr || !curr_.map || !curr_.map->contains(t)) {
            return true;
        }
        const auto idx = static_cast<std::size_t>(t.y) * static_cast<std::size_t>(curr_.map->width()) +
                         static_cast<std::size_t>(t.x);
        return static_cast<sim::Fog>((*fog)[idx]) != sim::Fog::Unexplored;
    }

    [[nodiscard]] bool sees_entity(const sim::SnapshotEntity& e) const {
        if (e.garrisoned) {
            return false;  // inside a tower: counted in it, not drawn
        }
        return !view_player_ || e.owner == *view_player_ || (e.seen_by & (1U << *view_player_)) != 0;
    }

    [[nodiscard]] bool shows_object(const sim::SnapshotObject& o) const {
        if (!view_player_) {
            return true;
        }
        if (o.kind == sim::ObjectKind::Resource) {
            for (std::int32_t y = o.origin.y; y < o.origin.y + o.size; ++y) {
                for (std::int32_t x = o.origin.x; x < o.origin.x + o.size; ++x) {
                    if (tile_explored({x, y})) {
                        return true;
                    }
                }
            }
            return false;
        }
        return o.owner == *view_player_ || (o.seen_by & (1U << *view_player_)) != 0;
    }

    // Enemy buildings remembered by the watching player that they do not see now.
    void refresh_remembered() {
        remembered_objects_.clear();
        if (!view_player_ || *view_player_ >= curr_.memory.size()) {
            return;
        }
        for (const sim::RememberedBuilding& m : curr_.memory[*view_player_]) {
            const sim::SnapshotObject* live = find_object(entt::to_integral(m.entity));
            if (live != nullptr && shows_object(*live)) {
                continue;  // seen now: drawn as it is
            }
            sim::SnapshotObject r;
            r.id = entt::to_integral(m.entity);
            r.kind = sim::ObjectKind::Building;
            r.type = m.type;
            r.owner = m.owner;
            r.origin = m.footprint.origin;
            r.size = m.footprint.size;
            r.hp = m.hp;
            r.complete = m.complete;
            r.burned = m.burned;
            r.fire = m.burning ? 1 : 0;
            remembered_objects_.push_back(r);
        }
    }

    // Click (no rectangle) with no units under it: an own building is selected.
    // Only own units are selected; the positions of the last frame are used,
    // which is what the player was seeing.
    void finish_selection(render::Vec2 at, std::uint8_t clicks) {
        const bool click = !selection_.has_visible_rect();
        selection_.end_drag(at, window_.shift_held(), own_screen_entities_);
        selected_building_.reset();
        // Double click on an own unit: all of theirs of that type on screen.
        if (click && clicks >= 2 && selection_.selected().size() == 1) {
            const auto it = std::ranges::find(curr_.entities, selection_.selected().front(), &sim::SnapshotEntity::id);
            if (it != curr_.entities.end()) {
                const render::Vec2 screen = renderer_.screen_size();
                std::vector<std::uint32_t> same;
                for (const ScreenEntity& s : own_screen_entities_) {
                    const auto e = std::ranges::find(curr_.entities, s.id, &sim::SnapshotEntity::id);
                    if (e != curr_.entities.end() && e->type == it->type && s.pos.x >= 0.0f && s.pos.y >= 0.0f &&
                        s.pos.x <= screen.x && s.pos.y <= screen.y) {
                        same.push_back(s.id);
                    }
                }
                selection_.set(std::move(same));
            }
        }
        if (click && selection_.selected().empty()) {
            const sim::SnapshotObject* o = object_under(tile_at(at));
            if (o != nullptr && o->kind == sim::ObjectKind::Building && o->owner == local_) {
                selected_building_ = o->id;
            }
        }
    }

    [[nodiscard]] sim::Command local_command(sim::CommandType type) const {
        // Applied at the start of the next tick; in lockstep (M8) it will be scheduled a few
        // ticks later to absorb latency.
        sim::Command c;
        c.tick = world_->tick();
        c.player = local_;
        c.type = type;
        c.units = selection_.selected();
        return c;
    }

    // Enemy unit nearest to the cursor within the click radius (positions of the
    // last frame, what the player was seeing).
    [[nodiscard]] std::optional<std::uint32_t> enemy_unit_at(render::Vec2 screen_pos) const {
        const auto radius = static_cast<float>(data_.engine.selection.click_radius_px);
        std::optional<std::uint32_t> best;
        float best_d = radius * radius;
        for (std::size_t i = 0; i < screen_entities_.size(); ++i) {
            const sim::SnapshotEntity& se = curr_.entities[screen_index_[i]];
            if (se.owner == local_ || !sees_entity(se)) {
                continue;
            }
            const render::Vec2 d = screen_entities_[i].pos - screen_pos;
            const float dist = d.x * d.x + d.y * d.y;
            if (dist <= best_d) {
                best_d = dist;
                best = se.id;
            }
        }
        return best;
    }

    // Right click: attack an enemy (set a building on fire, or damage it with
    // siege); put out an own burning building; gather if there is a resource or a
    // finished own farm; build, repair or unload if it is another own
    // building; move in any other case. With Ctrl, attack-move: go to the destination fighting whatever is
    // met on the way.
    void issue_context_order(render::Vec2 screen_pos) {
        if (selection_.selected().empty()) {
            // Producing building selected: right click sets its rally point.
            if (selected_building_) {
                const sim::SnapshotObject* b = find_object(*selected_building_);
                if (b != nullptr && !data_.buildings.types[b->type].type.trains.empty()) {
                    sim::Command c = local_command(sim::CommandType::SetRally);
                    c.object = *selected_building_;
                    c.target = tile_at(screen_pos);
                    issue(std::move(c));
                }
            }
            return;
        }
        const sim::TileCoord tile = tile_at(screen_pos);
        const sim::SnapshotObject* o = object_under(tile);
        sim::Command c = local_command(sim::CommandType::Move);
        if (window_.ctrl_held()) {
            c.type = sim::CommandType::AttackMove;
            c.target = tile;
        } else if (const auto enemy = enemy_unit_at(screen_pos)) {
            c.type = sim::CommandType::Attack;
            c.object = *enemy;
        } else if (o != nullptr && o->kind == sim::ObjectKind::Building && o->owner != local_ &&
                   window_.ctrl_held() && data_.buildings.types[o->type].type.climbable) {
            c.type = sim::CommandType::Climb;  // Ctrl: take the wall with ladders
            c.object = o->id;
        } else if (o != nullptr && o->kind == sim::ObjectKind::Building && o->owner != local_) {
            c.type = sim::CommandType::Attack;
            c.object = o->id;
        } else if (o != nullptr && o->kind == sim::ObjectKind::Resource) {
            c.type = sim::CommandType::Gather;
            c.object = o->id;
        } else if (o != nullptr && o->kind == sim::ObjectKind::Building && o->owner == local_ &&
                   window_.shift_held()) {
            c.type = sim::CommandType::Demolish;  // Shift: dismantle it (leaves recoverable rubble)
            c.object = o->id;
        } else if (o != nullptr && o->kind == sim::ObjectKind::Building && o->owner == local_ && o->fire > 0) {
            c.type = sim::CommandType::Extinguish;  // own burning building: put it out
            c.object = o->id;
        } else if (o != nullptr && o->kind == sim::ObjectKind::Building && o->owner == local_ && o->complete &&
                   data_.buildings.types[o->type].type.farm_food > 0 && !o->burned &&
                   o->hp >= data_.buildings.types[o->type].type.hp) {
            c.type = sim::CommandType::Gather;  // own farm finished and intact: farm it
            c.object = o->id;
        } else if (o != nullptr && o->kind == sim::ObjectKind::Building && o->owner == local_) {
            c.type = sim::CommandType::Build;
            c.object = o->id;
            // Finished medical post in use: the wounded are admitted; villagers, if it does not
            // need repairing, stay as nurses; the rest, the usual order.
            const BuildingInfo& binfo = data_.buildings.types[o->type];
            if (binfo.type.beds > 0 && o->complete && !o->burned && o->hp >= binfo.type.hp) {
                sim::Command treat = local_command(sim::CommandType::Treat);
                treat.object = o->id;
                treat.units.clear();
                sim::Command tend = local_command(sim::CommandType::Tend);
                tend.object = o->id;
                tend.units.clear();
                std::erase_if(c.units, [&](std::uint32_t id) {
                    const auto it = std::ranges::find(curr_.entities, id, &sim::SnapshotEntity::id);
                    if (it == curr_.entities.end()) {
                        return false;
                    }
                    const sim::UnitType& ut = data_.units.types[it->type].type;
                    if (ut.worker || ut.care_skill > 0) {
                        tend.units.push_back(id);  // villagers (nurses) and surgeons
                        return true;
                    }
                    if (ut.treatable && it->hp < it->max_hp) {
                        treat.units.push_back(id);
                        return true;
                    }
                    return false;
                });
                for (sim::Command* sub : {&treat, &tend}) {
                    if (!sub->units.empty()) {
                        issue(std::move(*sub));
                    }
                }
                if (c.units.empty()) {
                    return;
                }
            }
            // Finished tower: the troops (not villagers or baggage) garrison it.
            if (binfo.type.garrison > 0 && o->complete) {
                sim::Command garrison = local_command(sim::CommandType::Garrison);
                garrison.object = o->id;
                garrison.units.clear();
                std::erase_if(c.units, [&](std::uint32_t id) {
                    const auto it = std::ranges::find(curr_.entities, id, &sim::SnapshotEntity::id);
                    if (it == curr_.entities.end()) {
                        return false;
                    }
                    const sim::UnitType& ut = data_.units.types[it->type].type;
                    const bool troop = !ut.worker && ut.convoy_capacity == 0 && !ut.combat.buildings_only &&
                                       ut.combat.auto_attack;
                    if (troop) {
                        garrison.units.push_back(id);
                    }
                    return troop;
                });
                if (!garrison.units.empty()) {
                    issue(std::move(garrison));
                }
                if (c.units.empty()) {
                    return;
                }
            }
            // Baggage, to an own market: caravan route.
            if (binfo.type.market && o->complete) {
                sim::Command route = local_command(sim::CommandType::TradeRoute);
                route.object = o->id;
                route.units.clear();
                std::erase_if(c.units, [&](std::uint32_t uid) {
                    const auto it = std::ranges::find(curr_.entities, uid, &sim::SnapshotEntity::id);
                    const bool carrier =
                        it != curr_.entities.end() && data_.units.types[it->type].type.convoy_capacity > 0;
                    if (carrier) {
                        route.units.push_back(uid);
                    }
                    return carrier;
                });
                if (!route.units.empty()) {
                    issue(std::move(route));
                }
                if (c.units.empty()) {
                    return;
                }
            }
                        // Baggage, to a building that resupplies: convoy route (camp) or load
            // and stay; the rest of the selection, the usual order.
            if (data_.buildings.types[o->type].type.supplies) {
                sim::Command convoy = local_command(sim::CommandType::Convoy);
                convoy.object = o->id;
                convoy.units.clear();
                std::erase_if(c.units, [&](std::uint32_t id) {
                    const auto it = std::ranges::find(curr_.entities, id, &sim::SnapshotEntity::id);
                    const bool carrier =
                        it != curr_.entities.end() && data_.units.types[it->type].type.convoy_capacity > 0;
                    if (carrier) {
                        convoy.units.push_back(id);
                    }
                    return carrier;
                });
                if (!convoy.units.empty()) {
                    issue(std::move(convoy));
                }
                if (c.units.empty()) {
                    return;
                }
            }
        } else {
            c.target = tile;
            if (window_.shift_held()) {
                c.kind = sim::kQueueMove;  // Shift: queued after the movement in progress
            }
        }
        issue(std::move(c));
    }

    [[nodiscard]] sim::TileCoord ghost_origin(sim::TileCoord hover, sim::BuildingTypeId type) const {
        const std::int32_t size = data_.buildings.types[type].type.size;
        return {hover.x - size / 2, hover.y - size / 2};
    }

    // Places the building in progress under the cursor with the selected villagers. With
    // Shift, more of the same type keep being placed.
    void place_at(render::Vec2 screen_pos) {
        const sim::BuildingTypeId type = *placing_;
        sim::Command c = local_command(sim::CommandType::Place);
        c.kind = type;
        c.target = ghost_origin(tile_at(screen_pos), type);
        issue(std::move(c));
        if (!window_.shift_held()) {
            placing_.reset();
        }
    }

    // Debug overlays. They read the registry read-only: they are tools,
    // not game presentation, and do not go through the snapshot.
    void build_overlays() {
        tints_.clear();
        if (selected_building_) {
            if (const sim::SnapshotObject* b = find_object(*selected_building_); b != nullptr && b->rally.x >= 0) {
                tints_.push_back({b->rally, data_.engine.view.marker_selected_color});  // rally point
            }
        }
        path_points_.clear();
        const sim::MovementSystem& mv = world_->movement();
        const auto& reg = world_->registry();
        if (show_portals_) {
            for (std::size_t n = 0; n < mv.hpa().node_count(); ++n) {
                tints_.push_back({mv.hpa().node_tile(n), data_.engine.view.debug_overlay_color});
            }
        }
        const sim::FlowField* field = nullptr;
        for (const std::uint32_t id : selection_.selected()) {
            const auto e = static_cast<entt::entity>(id);
            if (!reg.valid(e)) {
                continue;
            }
            const sim::MoveGoal* goal = reg.try_get<sim::MoveGoal>(e);
            if (goal != nullptr && field == nullptr) {
                field = mv.flow_field_of(*goal);
            }
            const sim::PathFollow* follow = reg.try_get<sim::PathFollow>(e);
            if (!show_paths_ || follow == nullptr) {
                continue;
            }
            auto add_point = [&](sim::TileCoord t) {
                const render::Vec2 center{static_cast<float>(t.x) + 0.5f, static_cast<float>(t.y) + 0.5f};
                path_points_.push_back(camera_.world_to_screen(proj_.tile_to_world(center)));
            };
            for (std::size_t i = follow->next_tile; i < follow->segment.size(); ++i) {
                add_point(follow->segment[i]);
            }
            for (std::size_t i = follow->next_waypoint; i < follow->waypoints.size(); ++i) {
                add_point(follow->waypoints[i]);
            }
        }
        if (show_flow_ && field != nullptr) {
            // Tint proportional to the closeness to the destination, only on visible tiles.
            const render::Vec2 screen = renderer_.screen_size();
            const sim::TileMap& map = world_->map();
            std::int32_t max_cost = 1;
            render::for_each_visible_tile(proj_, camera_, screen, map.width(), map.height(), [&](std::int32_t i, std::int32_t j) {
                const std::int32_t c = field->cost(mv.grid(), {i, j});
                if (c != sim::kUnreached) {
                    max_cost = std::max(max_cost, c);
                }
            });
            render::for_each_visible_tile(proj_, camera_, screen, map.width(), map.height(), [&](std::int32_t i, std::int32_t j) {
                const std::int32_t c = field->cost(mv.grid(), {i, j});
                if (c == sim::kUnreached) {
                    return;
                }
                render::Rgba color = data_.engine.view.debug_overlay_color;
                color[3] = static_cast<std::uint8_t>(color[3] * (max_cost - c) / max_cost);
                tints_.push_back({{i, j}, color});
            });
        }
    }

    void simulate(std::int64_t frame_ns) {
        if (editor_ != nullptr || briefing_open_) {
            return;  // the editor does not simulate; with the briefing open, the match has not started yet
        }
        std::int64_t sim_ns = frame_ns;
        if (player_) {
            const bool stopped = paused_ || player_->finished(*world_);
            sim_ns = stopped ? 0 : frame_ns * data_.engine.replay.speeds[speed_index_];
        }
        if (net_ != nullptr) {
            net_->poll(0);
            net_waiting_ = false;
            if (net_->desync() && !desync_reported_) {
                desync_reported_ = true;
                write_crash_report(std::format("network desynchronisation: {}", net_->error()));
            }
        }
        const StepPlan plan = clock_.advance(sim_ns);
        const auto start = SteadyClock::now();
        for (std::int32_t i = 0; i < plan.ticks; ++i) {
            REALMS_PROFILE_ZONE_NAMED("sim_tick");
            if (player_ && player_->finished(*world_)) {
                break;
            }
            // On the network, a turn only starts with everyone's orders: if some are missing, this
            // frame advances no further (the match goes at the pace of the slowest).
            if (net_ != nullptr &&
                !net_->begin_tick(*world_, [this](sim::Command c) { recorder_->issue(*world_, std::move(c)); })) {
                net_waiting_ = net_->state() == LockstepState::Running;
                break;
            }
            std::swap(prev_, curr_);
            if (player_) {
                player_->before_step(*world_);
            }
            world_->step();
            if (player_) {
                player_->after_step(*world_);
            } else {
                recorder_->after_step(*world_);
            }
            world_->write_snapshot(curr_);
            if (sounds_) {
                sounds_->on_tick(prev_, curr_, local_, [this](sim::Position p) { return locate(p); },
                                 renderer_.screen_size(), now_ms());
            }
            if (!player_) {
                for (const Alert& a : alerts_.update(prev_, curr_, local_)) {
                    if (sounds_) {
                        sounds_->on_alert(a.kind, now_ms());
                    }
                }
            }
        }
        if (plan.ticks > 0) {
            const double per_tick = elapsed_ms(start) / plan.ticks;
            stats_.sim_ms_per_tick += kSmoothing * (per_tick - stats_.sim_ms_per_tick);
            stats_.state_hash = world_->state_hash();
        }
        if (plan.dropped_ticks > 0) {
            spdlog::warn("Slow frame: {} ticks discarded", plan.dropped_ticks);
        }
        stats_.frame_ms = static_cast<double>(frame_ns) / kNsPerMs;
        stats_.ticks_this_frame = plan.ticks;
        stats_.dropped_ticks_total += plan.dropped_ticks;
        stats_.alpha = plan.alpha;
    }

    void update_camera(std::int64_t frame_ns) {
        const render::Vec2 screen = renderer_.screen_size();
        CameraInput input;
        if (!renderer_.ui_wants_keyboard()) {
            const platform::ScrollKeys keys = window_.scroll_keys();
            input.left = keys.left;
            input.right = keys.right;
            input.up = keys.up;
            input.down = keys.down;
        }
        const platform::MouseState mouse = window_.mouse();
        input.mouse = {mouse.x, mouse.y};
        // During a selection drag the edge does not scroll: the rectangle would move under the mouse.
        input.mouse_in_window = mouse.in_window && !selection_.dragging() && !renderer_.ui_wants_mouse();

        const float dt = std::min(static_cast<float>(frame_ns) / kNsPerSecondF, kMaxCameraDtS);
        camera_.origin = camera_.origin + camera_scroll(data_.engine.camera, input, screen, dt);
        const sim::TileMap& map = world_->map();
        camera_.clamp_to_map(proj_, map.width(), map.height(), screen);
    }

    // Interpolates each marker between the last two ticks and projects it to the screen.
    void build_screen_entities() {
        screen_entities_.clear();
        screen_index_.clear();
        const bool can_interpolate = prev_.entities.size() == curr_.entities.size();
        const auto a = static_cast<float>(stats_.alpha);
        moving_.assign(curr_.entities.size(), false);
        // Figures are clicked by the body, not by the feet.
        const render::Vec2 lift{0.0f, art_ ? -static_cast<float>(data_.engine.view.unit_pick_lift_px) : 0.0f};
        for (std::size_t i = 0; i < curr_.entities.size(); ++i) {
            const sim::SnapshotEntity& c = curr_.entities[i];
            render::Vec2 tile{fixed_to_float(c.pos.x), fixed_to_float(c.pos.y)};
            if (can_interpolate && prev_.entities[i].id == c.id) {
                const render::Vec2 p{fixed_to_float(prev_.entities[i].pos.x), fixed_to_float(prev_.entities[i].pos.y)};
                const render::Vec2 step = tile - p;
                if (step.x != 0.0f || step.y != 0.0f) {
                    moving_[i] = true;
                    // On screen, x grows with (dx - dy): hence where it faces.
                    const float dx = step.x - step.y;
                    if (dx != 0.0f) {
                        facing_left_[c.id] = dx < 0.0f;
                    }
                }
                tile = p + step * a;
            }
            if (c.has_target) {
                const float dx = (fixed_to_float(c.target_pos.x) - fixed_to_float(c.target_pos.y)) - (tile.x - tile.y);
                if (dx != 0.0f && !moving_[i]) {
                    facing_left_[c.id] = dx < 0.0f;
                }
            }
            screen_entities_.push_back({c.id, camera_.world_to_screen(proj_.tile_to_world(tile)) + lift});
        }
        own_screen_entities_.clear();
        for (std::size_t i = 0; i < curr_.entities.size(); ++i) {
            if (curr_.entities[i].owner == local_) {
                own_screen_entities_.push_back(screen_entities_[i]);
            }
        }
        // Painting order: from back (small y) to front. A permutation is sorted
        // to carry the type of each unit with its position.
        order_.resize(screen_entities_.size());
        for (std::size_t i = 0; i < order_.size(); ++i) {
            order_[i] = i;
        }
        std::ranges::stable_sort(order_, {}, [this](std::size_t i) { return screen_entities_[i].pos.y; });
        sorted_.clear();
        for (const std::size_t i : order_) {
            if (!sees_entity(curr_.entities[i])) {
                continue;  // out of the watching player's sight
            }
            sorted_.push_back(screen_entities_[i]);
            screen_index_.push_back(i);
        }
        screen_entities_.swap(sorted_);
    }

    [[nodiscard]] std::optional<sim::TileCoord> hovered_tile() const {
        const platform::MouseState mouse = window_.mouse();
        if (!mouse.in_window || renderer_.ui_wants_mouse()) {
            return std::nullopt;
        }
        const render::Vec2 tile = proj_.world_to_tile(camera_.screen_to_world({mouse.x, mouse.y}));
        const sim::TileCoord c{static_cast<std::int32_t>(std::floor(tile.x)), static_cast<std::int32_t>(std::floor(tile.y))};
        if (!curr_.map || !curr_.map->contains(c)) {
            return std::nullopt;
        }
        return c;
    }

    void draw_ui(const std::optional<sim::TileCoord>& hover) {
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        if (editor_ != nullptr) {
            draw_editor(display, hover);
        }
        draw_resource_bar(display);
        draw_selection_panel(display);
        draw_outcome(display);
        draw_objectives(display);
        draw_briefing(display);
        draw_replay_panel(display);
        draw_help(display);
        draw_alerts(display);
        draw_notice(display);
        if (net_ != nullptr) {
            draw_net(display);
        }
        draw_minimap();
        draw_hover_tooltip(hover);
        draw_night();
        draw_unit_labels();
        if (show_debug_) {
            draw_debug(display, hover);
        }
    }

    // Debug panels (F1): performance, movement, combat and the tile under the mouse.
    void draw_debug(const ImVec2& display, const std::optional<sim::TileCoord>& hover) {
        ImGui::SetNextWindowPos({kPanelMarginPx, kPanelMarginPx}, ImGuiCond_FirstUseEver);
        ImGui::Begin(T("Debug"), nullptr, ImGuiWindowFlags_AlwaysAutoResize);
        ImGui::Text(T("GPU backend: %s"), renderer_.driver_name());
        ImGui::Text(T("Frame: %.2f ms (%.0f FPS)"), stats_.frame_ms,
                    stats_.frame_ms > 0.0 ? 1000.0 / stats_.frame_ms : 0.0);
        ImGui::Text(T("Scene: %.3f ms · submit: %.3f ms (includes vsync)"), stats_.scene_ms, stats_.submit_ms);
        ImGui::Text(T("Sprites: %zu (%d tiles, %d objects, %d markers), 1 draw call"),
                    renderer_.sprites_last_frame(), stats_.scene.tiles_drawn, stats_.scene.objects_drawn,
                    stats_.scene.markers_drawn);
        ImGui::Separator();
        ImGui::Text(T("Tick: %u"), curr_.tick);
        ImGui::Text(T("Ticks this frame: %d"), stats_.ticks_this_frame);
        ImGui::Text(T("Simulation: %.3f ms/tick (average)"), stats_.sim_ms_per_tick);
        ImGui::Text(T("Dropped ticks (total): %lld"), static_cast<long long>(stats_.dropped_ticks_total));
        ImGui::Text(T("alpha: %.3f"), stats_.alpha);
        ImGui::Text(T("State hash: %016llx"), static_cast<unsigned long long>(stats_.state_hash));
        ImGui::Separator();
        const sim::MovementTickStats& mv = world_->movement().last_stats();
        ImGui::Text(T("Movement: %d moving · %d paths solved, %d pending"), mv.moving_units, mv.paths_solved,
                    mv.paths_pending);
        ImGui::Text(T("Nodes expanded last tick: %lld · flow fields: %d"),
                    static_cast<long long>(mv.nodes_expanded), mv.flow_fields_built);
        ImGui::Text(T("HPA*: %zu nodes, %zu edges · sectors rebuilt last tick: %d"),
                    world_->movement().hpa().node_count(), world_->movement().hpa().edge_count(), mv.sectors_rebuilt);
        ImGui::Checkbox(T("HPA* portals"), &show_portals_);
        ImGui::SameLine();
        ImGui::Checkbox(T("Path"), &show_paths_);
        ImGui::SameLine();
        ImGui::Checkbox(T("Flow field"), &show_flow_);
        const sim::CombatTickStats& cb = world_->combat().last_stats();
        ImGui::Text(T("Combat: %d blows, %d missiles (%d hits, %d misses), %d deaths last tick"),
                    cb.melee_hits, cb.projectiles_fired, cb.projectiles_hit, cb.projectiles_missed, cb.kills);
        ImGui::End();

        // Top right, anchored by its top-right corner.
        ImGui::SetNextWindowPos({display.x - kPanelMarginPx, kPanelMarginPx}, ImGuiCond_FirstUseEver, {1.0f, 0.0f});
        ImGui::Begin(T("Tile"), nullptr, ImGuiWindowFlags_AlwaysAutoResize);
        if (hover && curr_.map) {
            const sim::TileMap& map = *curr_.map;
            const sim::TerrainId id = map.terrain(*hover);
            const TerrainInfo& info = data_.terrain.types[id];
            ImGui::Text("(%d, %d)", hover->x, hover->y);
            ImGui::Text(T("Terrain: %s (id %u)"), N(info.name), static_cast<unsigned>(id));
            ImGui::Text(T("Passable: %s"), info.passable ? T("yes") : T("no"));
            ImGui::Text(T("Height: %u"), static_cast<unsigned>(map.elevation(*hover)));
            if (const sim::SnapshotObject* o = object_under(*hover)) {
                if (o->kind == sim::ObjectKind::Resource) {
                    const NodeInfo& n = data_.nodes.types[o->type];
                    ImGui::Text(T("%s: %d %s left"), N(n.name), o->amount,
                                T(resource_key(n.type.kind).data()));
                } else {
                    ImGui::Text(T("%s of player %u"), N(data_.buildings.types[o->type].name),
                                static_cast<unsigned>(o->owner));
                }
            }
        } else {
            ImGui::TextDisabled("%s", T("Hover over the map"));
        }
        ImGui::End();
    }

    // Non-zero resources of a store or a load, e.g. "food 21 · wood 6".
    [[nodiscard]] static std::string stock_text(const sim::Stock& s) {
        std::string out;
        for (std::size_t r = 0; r < sim::kResourceCount; ++r) {
            if (s[r] != 0) {
                out += std::format("{}{} {}", out.empty() ? "" : " · ", T(resource_key(static_cast<sim::Resource>(r)).data()), s[r]);
            }
        }
        return out.empty() ? std::string(T("nothing")) : out;
    }

    [[nodiscard]] static const char* convoy_text(sim::ConvoyTask t) {
        switch (t) {
            case sim::ConvoyTask::Load:
                return T("going to load");
            case sim::ConvoyTask::Unload:
                return T("carrying the load to the camp");
            case sim::ConvoyTask::Idle:
                break;
        }
        return T("halted: supplying nearby troops");
    }

    [[nodiscard]] bool out_of_ammo(const sim::SnapshotEntity& e) const {
        return data_.units.types[e.type].type.supply.ammo > 0 && e.ammo <= 0;
    }

    // Rations and ammunition of an own unit (what the player knows about theirs).
    void draw_supply_text(const sim::SnapshotEntity& e) const {
        const sim::SupplyStats& st = data_.units.types[e.type].type.supply;
        if (st.rations > 0) {
            ImGui::Text(T("rations %d/%d"), e.rations, st.rations);
            if (st.ammo > 0) {
                ImGui::SameLine();
            }
        }
        if (st.ammo > 0) {
            ImGui::Text(T("ammunition %d/%d"), e.ammo, st.ammo);
        }
        if (e.hungry) {
            ImGui::TextColored(kWarnColor, T("hungry: fights and works worse%s"),
                               st.starves ? T("; will start losing health") : "");
        }
        if (out_of_ammo(e)) {
            ImGui::TextColored(kWarnColor, "%s", T("out of ammunition: cannot shoot"));
        }
        if (e.sick) {
            ImGui::TextColored(kWarnColor, "%s",
                               T("sick: fights and marches worse and loses health; recovers sooner at a medical post"));
        }
    }

    // Market (C3): buy and sell lots for gold at the current prices.
    void draw_market(const sim::SnapshotObject& o, std::uint32_t id) {
        if (!data_.buildings.types[o.type].type.market || !world_->market().enabled()) {
            return;
        }
        const sim::MarketParams& mp = world_->market().params();
        ImGui::SeparatorText(TF("Market (lots of {})", mp.lot).c_str());
        ImGui::TextDisabled("%s", T("Right-click with baggage: caravan from your nearest market"));
        static constexpr std::array<const char*, sim::kResourceCount> kNames{TK("food"), TK("wood"), TK("stone"), TK("gold"), TK("iron")};
        for (std::size_t r = 0; r < sim::kResourceCount; ++r) {
            if (mp.base_price[r] <= 0) {
                continue;
            }
            ImGui::Text(T("%s: buy %d, sell %d"), T(kNames[r]), curr_.market_prices[r], world_->market().sell_price(r));
            ImGui::SameLine();
            ImGui::PushID(static_cast<int>(r));
            if (ImGui::SmallButton(T("Buy"))) {
                sim::Command c = local_command(sim::CommandType::Trade);
                c.units.clear();
                c.object = id;
                c.kind = static_cast<std::uint8_t>(r);
                issue(std::move(c));
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(T("Sell"))) {
                sim::Command c = local_command(sim::CommandType::Trade);
                c.units.clear();
                c.object = id;
                c.kind = static_cast<std::uint8_t>(r | sim::kSellBit);
                issue(std::move(c));
            }
            ImGui::PopID();
        }
    }

    // Blacksmith (C1): upgrades researched here, in progress, done or to do.
    void draw_research(const sim::SnapshotObject& o, std::uint32_t id) {
        const auto& ups = data_.buildings.upgrades;
        if (std::ranges::none_of(ups, [&](const UpgradeInfo& u) { return u.type.at == o.type; })) {
            return;
        }
        ImGui::SeparatorText(T("Upgrades"));
        const sim::PlayerState* me = local_ < curr_.players.size() ? &curr_.players[local_] : nullptr;
        const auto done = [&](std::size_t u) {
            return me != nullptr && u < me->researched.size() && me->researched[u] != 0;
        };
        if (o.research >= 0) {
            const UpgradeInfo& u = ups[static_cast<std::size_t>(o.research)];
            ImGui::ProgressBar(static_cast<float>(o.research_progress) / static_cast<float>(u.type.research_ticks),
                               {-1.0f, 0.0f}, N(u.name));
            if (ImGui::SmallButton(T("Cancel (cost refunded)"))) {
                sim::Command c = local_command(sim::CommandType::CancelTrain);
                c.units.clear();
                c.object = id;
                issue(std::move(c));
            }
        }
        for (std::size_t i = 0; i < ups.size(); ++i) {
            const UpgradeInfo& u = ups[i];
            if (u.type.at != o.type) {
                continue;
            }
            if (done(i)) {
                ImGui::TextDisabled(T("%s: done"), N(u.name));
                continue;
            }
            const bool ready = !u.type.requires_upgrade || done(*u.type.requires_upgrade);
            ImGui::BeginDisabled(!ready || o.research >= 0 || me == nullptr || !affordable(me->stock, u.type.cost));
            if (ImGui::Button(std::format("{} ({})", N(u.name), cost_text(u.type.cost)).c_str())) {
                sim::Command c = local_command(sim::CommandType::Research);
                c.units.clear();
                c.object = id;
                c.kind = static_cast<std::uint8_t>(i);
                issue(std::move(c));
            }
            ImGui::EndDisabled();
        }
    }

    // Medical state of a unit.
    void draw_care_text(const sim::SnapshotEntity& e) const {
        if (e.admitted) {
            ImGui::TextColored({0.6f, 0.85f, 1.0f, 1.0f}, "%s", T("admitted to a medical post: not fighting"));
        } else if (e.care_post != sim::kNoObject) {
            ImGui::TextDisabled("%s", T("wounded, on the way to the medical post"));
        }
        if (e.reorganizing) {
            ImGui::TextColored(kWarnColor, "%s", T("regrouping: not attacking yet"));
        }
        if (e.morale >= 0) {
            ImGui::Text(T("morale %d %%"), e.morale * kPercent / sim::kFullMorale);
        }
        if (e.routing) {
            ImGui::TextColored(kWarnColor, "%s", T("routing: flees and ignores orders until it rallies"));
        }
        if (e.caravan) {
            ImGui::TextDisabled("%s", T("caravan between markets: each arrival yields gold"));
        }
        if (e.climbing) {
            ImGui::TextColored(kWarnColor, "%s", T("climbing a ladder: not fighting and exposed"));
        }
        if (e.formation != sim::FormationKind::None) {
            static constexpr std::array<const char*, 4> kNames{"", TK("line"), TK("column"), TK("square")};
            ImGui::Text(T("in %s%s"), T(kNames[static_cast<std::size_t>(e.formation)]),
                        e.formation_active ? "" : T(" (too few to form up: no effect)"));
        }
        if (e.fatigue >= 0) {
            ImGui::Text(T("fatigue %d %%%s"), e.fatigue * kPercent / sim::kFullFatigue,
                        e.forced_march ? T(" · forced march") : "");
        }
    }

    // Help (F2): controls and the legend of the markers.
    void draw_help(const ImVec2& display) {
        if (!show_help_) {
            ImGui::SetNextWindowPos({display.x - kPanelMarginPx, display.y - kPanelMarginPx}, ImGuiCond_Always,
                                    {1.0f, 1.0f});
            ImGui::Begin("AyudaOculta", nullptr,
                         ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoInputs);
            ImGui::TextDisabled("%s", TF("{}: help · {}: debug", key_label(KeyAction::Help), key_label(KeyAction::Debug)).c_str());
            ImGui::End();
            return;
        }
        ImGui::SetNextWindowPos({display.x - kPanelMarginPx, display.y - kPanelMarginPx}, ImGuiCond_FirstUseEver,
                                {1.0f, 1.0f});
        ImGui::Begin(T("Help (F2)"), &show_help_, ImGuiWindowFlags_AlwaysAutoResize);
        ImGui::SeparatorText(T("Mouse"));
        ImGui::BulletText("%s", T("Click or drag: select your units (Shift: add)"));
        ImGui::BulletText("%s", T("Click one of your buildings: see its panel and train units"));
        ImGui::BulletText("%s", T("Right-click the ground: move"));
        ImGui::BulletText("%s", T("Right-click an enemy: attack (without siege engines, buildings are set on fire)"));
        ImGui::BulletText("%s", T("Right-click a resource or farm: gather (villagers)"));
        ImGui::BulletText("%s", T("Right-click one of your buildings: build, repair or unload"));
        ImGui::BulletText("%s", T("Right-click one of your burning buildings: put it out"));
        ImGui::BulletText("%s", T("Ctrl + right-click: attack-move"));
        ImGui::BulletText("%s", T("Shift + right-click one of your buildings: dismantle it"));
        ImGui::BulletText("%s", T("Shift + right-click the ground: add a waypoint"));
        ImGui::BulletText("%s", T("Selected building + right-click: rally point"));
        ImGui::BulletText("%s", T("Double-click a unit: all of its type on screen"));
        ImGui::SeparatorText(T("Keyboard"));
        ImGui::BulletText("%s", TF("{}, {}, {}, {} or {}, {}, {}, {}, or the window edge: move the camera",
                                   key_label(KeyAction::CameraLeft), key_label(KeyAction::CameraRight),
                                   key_label(KeyAction::CameraUp), key_label(KeyAction::CameraDown),
                                   key_label(KeyAction::CameraLeftAlt), key_label(KeyAction::CameraRightAlt),
                                   key_label(KeyAction::CameraUpAlt), key_label(KeyAction::CameraDownAlt))
                                    .c_str());
        ImGui::BulletText("%s", T("Esc: cancel placement or clear the selection"));
        ImGui::BulletText("%s", T("Ctrl + 1-9: store group; 1-9: select it"));
        ImGui::BulletText("%s", TF("{}: go to the last alert · {}: save the game", key_label(KeyAction::LastAlert),
                                   key_label(KeyAction::QuickSave))
                                    .c_str());
        ImGui::BulletText("%s", TF("{}: back to the menu (the game is recorded)", key_label(KeyAction::Menu)).c_str());
        ImGui::BulletText("%s", TF("{}: debug data · {}: this help", key_label(KeyAction::Debug),
                                   key_label(KeyAction::Help))
                                    .c_str());
        ImGui::SeparatorText(T("Legend"));
        ImGui::BulletText("%s", T("Each figure wears its player's colour; the initial only shows as a warning"));
        ImGui::BulletText("%s", T("Coloured dot: what a villager carries"));
        ImGui::BulletText("%s", T("Red initial: hungry or out of ammunition"));
        ImGui::BulletText("%s", T("Yellow initial: routing (flees and ignores orders)"));
        ImGui::BulletText("%s", T("Ctrl + right-click an enemy wall: climb it (levies and men-at-arms)"));
        ImGui::BulletText("%s", T("Right-click your own tower with troops: garrison it"));
        ImGui::SeparatorText(T("Logistics"));
        ImGui::BulletText("%s", T("Troops use up rations; missile troops, ammunition"));
        ImGui::BulletText("%s", T("They resupply next to the town centre, mill, barracks or a camp"));
        ImGui::BulletText("%s", T("Each ration costs food; ammunition, wood (and iron)"));
        ImGui::BulletText("%s", T("Camp: forward store filled by pack mules and carts"));
        ImGui::BulletText("%s", T("Baggage + right-click a camp: convoy route"));
        ImGui::BulletText("%s", T("Loaded, halted baggage: supplies nearby troops"));
        ImGui::BulletText("%s", T("Trebuchet: assembled in a camp from what the convoys bring"));
        ImGui::SeparatorText(T("Medicine"));
        ImGui::BulletText("%s", T("Wounded + right-click a medical post: they are admitted"));
        ImGui::BulletText("%s", T("Villagers or surgeons + right-click it: they tend it (surgeons heal better)"));
        ImGui::BulletText("%s", T("Aid post stabilises; field hospital and hospital heal fully"));
        ImGui::BulletText(T("Only light wounds (%d %% health or more) heal on their own; if the post falls, the patients die"),
                          data_.engine.world.medicine.light_wound_percent);
        ImGui::SeparatorText(T("Fog of war"));
        ImGui::BulletText("%s", T("Black: unexplored; dark: explored, not in sight now"));
        ImGui::BulletText("%s", T("Trees block sight; you see further from high ground"));
        ImGui::BulletText("%s", T("At night you see half as far; enemy buildings are remembered"));
        ImGui::BulletText("%s", T("Hover over something to see what it is"));
        ImGui::End();
    }

    // Text of the owner as seen by the local player.
    [[nodiscard]] std::string owner_text(sim::PlayerId owner) const {
        return owner == local_ ? std::string(T("yours")) : TF("enemy (player {})", owner);
    }

    // Name of what is under the mouse: the nearest unit within the click radius
    // or, if there is none, the building or resource of the tile.
    void draw_hover_tooltip(const std::optional<sim::TileCoord>& hover) {
        if (!hover || selection_.dragging()) {
            return;
        }
        const platform::MouseState mouse = window_.mouse();
        const render::Vec2 at{mouse.x, mouse.y};
        const auto radius = static_cast<float>(data_.engine.selection.click_radius_px);
        const sim::SnapshotEntity* best = nullptr;
        float best_d = radius * radius;
        for (std::size_t i = 0; i < screen_entities_.size(); ++i) {
            const render::Vec2 d = screen_entities_[i].pos - at;
            const float dist = d.x * d.x + d.y * d.y;
            if (dist <= best_d) {
                best_d = dist;
                best = &curr_.entities[screen_index_[i]];
            }
        }
        if (best != nullptr) {
            const UnitInfo& u = data_.units.types[best->type];
            ImGui::BeginTooltip();
            ImGui::Text("%s · %s", N(u.name), owner_text(best->owner).c_str());
            ImGui::Text(T("health %d/%d · level %d"), best->hp, best->max_hp, best->level);
            if (best->owner == local_) {
                draw_supply_text(*best);
            }
            draw_care_text(*best);
            if (best->carried > 0) {
                ImGui::Text(T("carrying %d %s"), best->carried, T(resource_key(best->carry_kind).data()));
            }
            ImGui::EndTooltip();
            return;
        }
        const sim::SnapshotObject* o = object_under(*hover);
        if (o == nullptr) {
            return;
        }
        ImGui::BeginTooltip();
        if (o->kind == sim::ObjectKind::Resource) {
            const NodeInfo& n = data_.nodes.types[o->type];
            ImGui::Text(T("%s: %d %s left"), N(n.name), o->amount,
                        T(resource_key(n.type.kind).data()));
        } else {
            const BuildingInfo& b = data_.buildings.types[o->type];
            ImGui::Text("%s · %s", N(b.name), owner_text(o->owner).c_str());
            ImGui::Text(T("health %d/%d%s"), o->hp, b.type.hp, o->complete ? "" : " · under construction");
            if (o->fire > 0) {
                ImGui::TextColored({1.0f, 0.5f, 0.1f, 1.0f}, "%s", T("on fire"));
            } else if (o->burned) {
                ImGui::TextColored({0.8f, 0.6f, 0.4f, 1.0f}, "%s", T("burnt out: not working"));
            }
        }
        ImGui::EndTooltip();
    }

    // Initial of the type next to each unit (to the right of the marker, so as not to cover its
    // colour or the health bar), on a dark box that reads on any terrain.
    // It goes on ImGui's background layer: above the scene and below the panels.
    // Minimap (top left): terrain with the watching player's fog, what
    // they see and remember, and the camera box. Click or drag: move the camera.
    void draw_minimap() {
        if (!curr_.map) {
            return;
        }
        const sim::TileMap& map = *curr_.map;
        const render::ViewParams& view = data_.engine.view;
        const auto width = static_cast<float>(view.minimap_width_px);
        const float k = width / static_cast<float>(map.width() + map.height());  // pixels per tile
        ImGui::SetNextWindowPos({kPanelMarginPx, kPanelMarginPx * 5.0f}, ImGuiCond_FirstUseEver);
        ImGui::Begin(T("Map"), nullptr,
                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoCollapse);
        const ImVec2 o = ImGui::GetCursorScreenPos();
        const auto to_mini = [&](float tx, float ty) {
            return ImVec2{o.x + (tx - ty) * k + width * 0.5f, o.y + (tx + ty) * k * 0.5f};
        };
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const std::int32_t cells = view.minimap_cells;
        const std::int32_t bw = std::max(1, (map.width() + cells - 1) / cells);
        const std::int32_t bh = std::max(1, (map.height() + cells - 1) / cells);
        const std::vector<std::uint8_t>* fog = view_fog();
        for (std::int32_t by = 0; by < map.height(); by += bh) {
            for (std::int32_t bx = 0; bx < map.width(); bx += bw) {
                const sim::TileCoord t{bx + bw / 2, by + bh / 2};
                const sim::TileCoord c{std::min(t.x, map.width() - 1), std::min(t.y, map.height() - 1)};
                const auto& rgb = data_.terrain.types[map.terrain(c)].color;
                render::Rgba col{rgb[0], rgb[1], rgb[2], 255};
                if (fog != nullptr) {
                    const auto f = static_cast<sim::Fog>(
                        (*fog)[static_cast<std::size_t>(c.y) * static_cast<std::size_t>(map.width()) +
                               static_cast<std::size_t>(c.x)]);
                    if (f == sim::Fog::Unexplored) {
                        col = view.fog_unexplored_color;
                    } else if (f == sim::Fog::Explored) {
                        col = shaded(col, view.fog_explored_shade_percent);
                    }
                }
                const auto x0 = static_cast<float>(bx);
                const auto y0 = static_cast<float>(by);
                const auto x1 = static_cast<float>(bx + bw);
                const auto y1 = static_cast<float>(by + bh);
                dl->AddQuadFilled(to_mini(x0, y0), to_mini(x1, y0), to_mini(x1, y1), to_mini(x0, y1),
                                  IM_COL32(col[0], col[1], col[2], 255));
            }
        }
        std::vector<render::Rgba> players;
        for (const auto& c : data_.engine.player_colors) {
            players.push_back(opaque(c));
        }
        std::vector<render::Rgba> nodes;
        for (const auto& n : data_.nodes.types) {
            nodes.push_back(opaque(n.color));
        }
        for (const MinimapDot& d : minimap_dots(curr_, view_player_, players, nodes)) {
            const auto x = static_cast<float>(d.origin.x);
            const auto y = static_cast<float>(d.origin.y);
            const auto s = static_cast<float>(std::max(d.size, 2));  // at least 2 tiles: so it shows
            dl->AddQuadFilled(to_mini(x, y), to_mini(x + s, y), to_mini(x + s, y + s), to_mini(x, y + s),
                              IM_COL32(d.color[0], d.color[1], d.color[2], 255));
        }
        // Outline of the map (the unexplored is almost black).
        const auto mw = static_cast<float>(map.width());
        const auto mh = static_cast<float>(map.height());
        dl->AddQuad(to_mini(0.0f, 0.0f), to_mini(mw, 0.0f), to_mini(mw, mh), to_mini(0.0f, mh),
                    IM_COL32(120, 120, 130, 255));
        // Camera box.
        const render::Vec2 screen = renderer_.screen_size();
        const auto corner = [&](float sx, float sy) {
            const render::Vec2 t = proj_.world_to_tile(camera_.screen_to_world({sx, sy}));
            return to_mini(t.x, t.y);
        };
        dl->AddQuad(corner(0.0f, 0.0f), corner(screen.x, 0.0f), corner(screen.x, screen.y), corner(0.0f, screen.y),
                    IM_COL32(255, 255, 255, 200));
        ImGui::InvisibleButton("minimap", {width, width * 0.5f});
        if (ImGui::IsItemActive()) {
            const ImVec2 m = ImGui::GetIO().MousePos;
            const float a = (m.x - o.x - width * 0.5f) / k;  // tx - ty
            const float b = (m.y - o.y) * 2.0f / k;          // tx + ty
            const render::Vec2 world = proj_.tile_to_world({(a + b) * 0.5f, (b - a) * 0.5f});
            camera_.origin = world - screen * 0.5f;
            camera_.clamp_to_map(proj_, map.width(), map.height(), screen);
        }
        ImGui::End();
    }

    [[nodiscard]] static const char* alert_text(AlertKind k) {
        switch (k) {
            case AlertKind::UnderAttack:
                return T("You are under attack!");
            case AlertKind::Fire:
                return T("A building is on fire!");
            case AlertKind::Hunger:
                return T("Your troops are hungry");
            case AlertKind::NoFood:
                return T("No food for rations");
            case AlertKind::UnitReady:
                return T("Unit ready");
            case AlertKind::Rout:
                return T("Your troops are fleeing!");
            case AlertKind::Sickness:
                return T("Sickness in the camp");
            case AlertKind::Count:
                break;
        }
        return "";
    }

    // Alerts below the resource bar, the most recent at the top.
    void draw_alerts(const ImVec2& display) {
        const auto shown = alerts_.shown(curr_.tick);
        if (shown.empty()) {
            return;
        }
        constexpr float kBelowBarPx = 48.0f;
        ImGui::SetNextWindowPos({display.x * 0.5f, kBelowBarPx}, ImGuiCond_Always, {0.5f, 0.0f});
        ImGui::Begin(T("Alerts"), nullptr,
                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoBackground);
        for (const Alert& a : shown) {
            const bool urgent = a.kind != AlertKind::UnitReady;
            ImGui::TextColored(urgent ? kWarnColor : ImVec4{0.7f, 0.9f, 0.7f, 1.0f}, "%s", alert_text(a.kind));
        }
        ImGui::TextDisabled("%s", TF("{}: go there", key_label(KeyAction::LastAlert)).c_str());
        ImGui::End();
    }

    // Short message (game saved).
    void draw_notice(const ImVec2& display) {
        if (notice_.empty() || curr_.tick - notice_tick_ > static_cast<sim::Tick>(data_.engine.alerts.show_ticks)) {
            return;
        }
        ImGui::SetNextWindowPos({display.x * 0.5f, display.y * 0.25f}, ImGuiCond_Always, {0.5f, 0.5f});
        ImGui::Begin(T("Notice"), nullptr,
                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoInputs);
        ImGui::TextUnformatted(notice_.c_str());
        ImGui::End();
    }

    // Networked match: chat, waiting and connection failure.
    void draw_net(const ImVec2& display) {
        ImGui::SetNextWindowPos({kPanelMarginPx, display.y * 0.5f}, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize({display.x * 0.3f, display.y * 0.25f}, ImGuiCond_FirstUseEver);
        ImGui::Begin(T("Chat"));
        draw_chat(*net_, data_, chat_input_);
        ImGui::End();
        if (net_waiting_) {
            ImGui::SetNextWindowPos({display.x * 0.5f, display.y * 0.35f}, ImGuiCond_Always, {0.5f, 0.5f});
            ImGui::Begin(T("Network"), nullptr,
                         ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoInputs);
            ImGui::TextUnformatted(T("Waiting for the other players..."));
            ImGui::End();
        }
        if (net_->state() == LockstepState::Failed) {
            ImGui::SetNextWindowPos({display.x * 0.5f, display.y * 0.5f}, ImGuiCond_Always, {0.5f, 0.5f});
            ImGui::Begin(T("Network game interrupted"), nullptr,
                         ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse);
            ImGui::TextUnformatted(net_->error().c_str());
            ImGui::TextUnformatted(T("The replay is saved up to this point."));
            if (ImGui::Button(T("Back to menu"))) {
                back_to_menu_ = true;
            }
            ImGui::End();
        }
    }

    // F5: saves the match (its replay so far) and says so on screen.
    void save_game() {
        const auto path = save_game_path(data_);
        if (auto ok = save_replay(path, recorder_->finish(*world_)); !ok) {
            spdlog::error("Could not save: {}", ok.error());
            notice_ = T("Could not save (details in realms.log)");
        } else {
            spdlog::info("Game saved to {}", path.string());
            notice_ = TF("Game saved: {}", path.filename().string());
        }
        notice_tick_ = curr_.tick;
    }

    // Space: the camera to the last alert that has a place.
    void jump_to_alert() {
        for (const Alert& a : alerts_.shown(curr_.tick)) {
            if (a.where.x >= 0) {
                const render::Vec2 world = proj_.tile_to_world(
                    {static_cast<float>(a.where.x) + 0.5f, static_cast<float>(a.where.y) + 0.5f});
                const render::Vec2 screen = renderer_.screen_size();
                camera_.origin = world - screen * 0.5f;
                camera_.clamp_to_map(proj_, world_->map().width(), world_->map().height(), screen);
                return;
            }
        }
    }

    // Night veil: more opaque the less light (over the scene, under the panels).
    void draw_night() const {
        const std::int32_t night = data_.engine.world.vision.night_sight_percent;
        if (curr_.daylight_percent >= kPercent || night >= kPercent) {
            return;
        }
        const render::Rgba& c = data_.engine.view.night_color;
        const std::int32_t alpha = c[3] * (kPercent - curr_.daylight_percent) / (kPercent - night);
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        ImGui::GetBackgroundDrawList()->AddRectFilled({0.0f, 0.0f}, display,
                                                      IM_COL32(c[0], c[1], c[2], std::clamp(alpha, 0, 255)));
    }

    void draw_unit_labels() {
        ImDrawList* draw = ImGui::GetBackgroundDrawList();
        constexpr ImU32 kBack = IM_COL32(0, 0, 0, 170);
        constexpr ImU32 kBackWarn = IM_COL32(170, 20, 20, 220);  // hungry or with no ammunition
        constexpr ImU32 kBackRout = IM_COL32(200, 160, 0, 230);  // routing
        constexpr ImU32 kText = IM_COL32(255, 255, 255, 255);
        constexpr float kPadPx = 1.0f;
        const auto radius = static_cast<float>(data_.engine.view.marker_radius_px);
        for (std::size_t i = 0; i < screen_entities_.size(); ++i) {
            const sim::SnapshotEntity& se = curr_.entities[screen_index_[i]];
            const std::string& label = data_.units.types[se.type].label;
            const bool warn = se.owner == local_ && (se.hungry || out_of_ammo(se));
            if (art_ && !warn && !se.routing) {
                continue;  // with art, the figure already says what it is: the initial only warns
            }
            const ImVec2 size = ImGui::CalcTextSize(label.c_str());
            const render::Vec2 p = screen_entities_[i].pos;
            const ImVec2 at{std::round(p.x + radius + kPadPx * 2.0f), std::round(p.y - size.y * 0.5f)};
            const ImU32 back = se.routing ? kBackRout : (warn ? kBackWarn : kBack);
            draw->AddRectFilled({at.x - kPadPx, at.y}, {at.x + size.x + kPadPx, at.y + size.y}, back);
            draw->AddText(at, kText, label.c_str());
        }
    }

    // Player: time, pause, speed and state of the verification in progress.
    void draw_replay_panel(const ImVec2& display) {
        if (!player_) {
            return;
        }
        ImGui::SetNextWindowPos({display.x * 0.5f, display.y - kPanelMarginPx}, ImGuiCond_FirstUseEver, {0.5f, 1.0f});
        ImGui::Begin(T("Replay"), nullptr, ImGuiWindowFlags_AlwaysAutoResize);
        const auto clock_text = [](sim::Tick t) {
            const auto seconds = t / static_cast<sim::Tick>(sim::kTicksPerSecond);
            constexpr sim::Tick kSecondsPerMinute = 60;
            return std::format("{}:{:02}", seconds / kSecondsPerMinute, seconds % kSecondsPerMinute);
        };
        ImGui::Text("%s / %s", clock_text(world_->tick()).c_str(), clock_text(replay_end_).c_str());
        ImGui::SameLine();
        if (ImGui::Button(paused_ ? T("Resume") : T("Pause"))) {
            paused_ = !paused_;
        }
        const auto& speeds = data_.engine.replay.speeds;
        for (std::size_t i = 0; i < speeds.size(); ++i) {
            ImGui::SameLine();
            const std::string label = std::format("x{}", speeds[i]);
            if (ImGui::RadioButton(label.c_str(), speed_index_ == i)) {
                speed_index_ = i;
            }
        }
        // View: everything, or what each player saw (fog of war).
        ImGui::TextUnformatted(T("View:"));
        ImGui::SameLine();
        if (ImGui::RadioButton(T("everything"), !view_player_)) {
            view_player_.reset();
        }
        for (std::size_t p = 0; p < curr_.players.size(); ++p) {
            ImGui::SameLine();
            const auto id = static_cast<sim::PlayerId>(p);
            if (ImGui::RadioButton(TF("player {}", p).c_str(), view_player_ == id)) {
                view_player_ = id;
            }
        }
        if (player_->diverged()) {
            ImGui::TextColored({1.0f, 0.35f, 0.3f, 1.0f}, T("Divergence at tick %u: the game no longer matches the recording"),
                               player_->diverged_at());
        } else {
            ImGui::TextDisabled(T("%zu hash checks passed%s"), player_->checkpoints_checked(),
                                player_->finished(*world_) ? T(" · end") : "");
        }
        ImGui::TextDisabled(T("Space: pause · 1-%zu: speed · no orders"), speeds.size());
        ImGui::End();
    }

    // Scenario objectives (F4): one's own, with their state, and the deadlines of the others.
    // In a tutorial (objectives_in_order), of one's own still to fulfil only the first is shown;
    // the keep ones are always shown, because they are conditions and not steps.
    void draw_objectives(const ImVec2& display) {
        const auto& objectives = data_.engine.world.scenario.objectives;
        if (objectives.empty() || curr_.objectives.size() != objectives.size()) {
            return;
        }
        const ObjectivesView view = objectives_view(objectives, curr_.objectives, local_, data_.objectives_in_order);
        constexpr float kMargin = 10.0f;
        constexpr float kTop = 40.0f;  // below the resource bar
        ImGui::SetNextWindowPos({display.x - kMargin, kTop}, ImGuiCond_Always, {1.0f, 0.0f});
        ImGui::Begin(T("Objectives"), nullptr,
                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoFocusOnAppearing);
        if (data_.objectives_in_order && view.steps > 0) {
            const std::size_t step = std::min(view.steps_done + 1, view.steps);
            ImGui::TextDisabled("%s", TF("Step {} of {}", step, view.steps).c_str());
        }
        for (const std::size_t i : view.shown) {
            const sim::Objective& o = objectives[i];
            const std::string text = i < data_.objective_texts.size() ? data_.objective_texts[i].get() : std::string();
            if (o.player == local_) {
                const sim::ObjectiveStatus s = curr_.objectives[i];
                const ImVec4 color = s == sim::ObjectiveStatus::Done     ? ImVec4{0.4f, 1.0f, 0.4f, 1.0f}
                                     : s == sim::ObjectiveStatus::Failed ? ImVec4{1.0f, 0.35f, 0.3f, 1.0f}
                                                                        : ImVec4{1.0f, 1.0f, 1.0f, 1.0f};
                const char* mark = s == sim::ObjectiveStatus::Done ? "[x]" : s == sim::ObjectiveStatus::Failed ? "[!]" : "[ ]";
                ImGui::TextColored(color, "%s %s", mark, text.c_str());
            } else {
                const sim::Tick left = o.ticks > curr_.tick ? o.ticks - curr_.tick : 0;
                const sim::Tick secs = left / static_cast<sim::Tick>(sim::kTicksPerSecond);
                constexpr sim::Tick kSecondsPerMinute = 60;
                ImGui::TextColored({1.0f, 0.8f, 0.3f, 1.0f}, T("%s · %u:%02u left"), text.c_str(), secs / kSecondsPerMinute,
                                   secs % kSecondsPerMinute);
            }
        }
        ImGui::End();
    }

    // Scenario briefing (F4) before starting.
    void draw_briefing(const ImVec2& display) {
        if (!briefing_open_) {
            return;
        }
        constexpr float kWidthShare = 0.5f;
        ImGui::SetNextWindowPos({display.x * 0.5f, display.y * 0.5f}, ImGuiCond_Always, {0.5f, 0.5f});
        ImGui::SetNextWindowSize({display.x * kWidthShare, 0.0f}, ImGuiCond_Always);
        ImGui::SetNextWindowFocus();
        ImGui::Begin(data_.scenario_name.empty() ? T("Briefing") : data_.scenario_name.get().c_str(), nullptr,
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize);
        ImGui::TextWrapped("%s", data_.scenario_briefing.get().c_str());
        if (ImGui::Button(T("Start"))) {
            briefing_open_ = false;
        }
        ImGui::End();
    }

    // Victory or defeat: the local player with no units or buildings loses; if all the
    // others who came to have something have lost everything, they win.
    // With objectives (F4), also: whoever fulfils them all wins; whoever fails a keep
    // objective, or sees someone else win, loses.
    void draw_outcome(const ImVec2& display) {
        if (curr_.players.size() <= local_) {
            return;
        }
        bool won = curr_.winner >= 0 && std::cmp_equal(curr_.winner, local_);
        bool lost = curr_.players[local_].defeated || (curr_.winner >= 0 && !won);
        const auto& objectives = data_.engine.world.scenario.objectives;
        for (std::size_t i = 0; i < objectives.size() && i < curr_.objectives.size(); ++i) {
            lost = lost || (objectives[i].player == local_ && curr_.objectives[i] == sim::ObjectiveStatus::Failed);
        }
        if (!lost && !won) {
            bool any_rival = false;
            bool all_defeated = true;
            for (std::size_t p = 0; p < curr_.players.size(); ++p) {
                if (p == local_ || !curr_.players[p].started) {
                    continue;
                }
                any_rival = true;
                all_defeated = all_defeated && curr_.players[p].defeated;
            }
            won = any_rival && all_defeated;
        }
        if (!won && !lost) {
            return;
        }
        won_ = won && !lost;
        ImGui::SetNextWindowPos({display.x * 0.5f, display.y * 0.35f}, ImGuiCond_Always, {0.5f, 0.5f});
        ImGui::Begin(T("Result"), nullptr,
                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove);
        constexpr float kOutcomeScale = 3.0f;  // banner font: three times the normal one
        ImGui::SetWindowFontScale(kOutcomeScale);
        ImGui::TextColored(won ? ImVec4{0.4f, 1.0f, 0.4f, 1.0f} : ImVec4{1.0f, 0.35f, 0.3f, 1.0f}, "%s",
                           won ? T("Victory!") : T("Defeat"));
        ImGui::SetWindowFontScale(1.0f);
        draw_stats_table();
        if (ImGui::Button(T("Back to menu"))) {
            back_to_menu_ = true;
        }
        ImGui::End();
    }

    // Match statistics, per player.
    void draw_stats_table() const {
        const auto mins = curr_.tick / static_cast<sim::Tick>(sim::kTicksPerSecond * 60);
        ImGui::Text(T("Duration: %u min"), mins);
        if (!ImGui::BeginTable("estadisticas", 7, ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit)) {
            return;
        }
        for (const char* h : {TK("Player"), TK("Gathered"), TK("Trained"), TK("Lost"), TK("Killed"),
                              TK("Buildings lost"), TK("Peak population")}) {
            ImGui::TableSetupColumn(T(h));
        }
        ImGui::TableHeadersRow();
        for (std::size_t p = 0; p < curr_.players.size(); ++p) {
            const sim::PlayerStats& s = curr_.players[p].stats;
            std::int32_t gathered = 0;
            for (const std::int32_t v : s.gathered) {
                gathered += v;
            }
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::Text("%zu%s", p, p == local_ ? T(" (you)") : "");
            for (const std::int32_t v : {gathered, s.units_trained, s.units_lost, s.enemies_killed, s.buildings_lost,
                                         s.peak_population}) {
                ImGui::TableNextColumn();
                ImGui::Text("%d", v);
            }
        }
        ImGui::EndTable();
    }

    // Top bar: resources and population of the local player.
    void draw_resource_bar(const ImVec2& display) {
        if (curr_.players.size() <= local_) {
            return;
        }
        const sim::PlayerState& ps = curr_.players[local_];
        ImGui::SetNextWindowPos({display.x * 0.5f, kPanelMarginPx}, ImGuiCond_Always, {0.5f, 0.0f});
        ImGui::Begin(T("Resources"), nullptr,
                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove);
        for (std::size_t r = 0; r < sim::kResourceCount; ++r) {
            const render::Rgba& c = data_.engine.view.resource_colors[r];
            constexpr float kChannelMax = 255.0f;
            ImGui::TextColored({static_cast<float>(c[0]) / kChannelMax, static_cast<float>(c[1]) / kChannelMax,
                                static_cast<float>(c[2]) / kChannelMax, 1.0f},
                               "%s %d",
                               T(resource_key(static_cast<sim::Resource>(r)).data()), ps.stock[r]);
            ImGui::SameLine();
        }
        ImGui::Text(T("· population %d/%d"), ps.population, ps.population_cap);
        // Campaign season (H2).
        const auto& season_names = data_.engine.season_names;
        if (static_cast<std::size_t>(curr_.season) < season_names.size()) {
            ImGui::SameLine();
            ImGui::Text("· %s", N(season_names[curr_.season]));
        }
        ImGui::End();
    }

    // Bottom panel: build menu with villagers selected, or the queue of the
    // selected building.
    void draw_selection_panel(const ImVec2& display) {
        // Always anchored by the bottom-left corner: it grows upwards.
        ImGui::SetNextWindowPos({kPanelMarginPx, display.y - kPanelMarginPx}, ImGuiCond_Always, {0.0f, 1.0f});
        ImGui::Begin(T("Selection"), nullptr, ImGuiWindowFlags_AlwaysAutoResize);
        const sim::Stock stock =
            curr_.players.size() > local_ ? curr_.players[local_].stock : sim::Stock{};
        if (selected_building_) {
            draw_building_panel(*selected_building_, stock);
        } else if (!selection_.selected().empty()) {
            std::int32_t workers = 0;
            for (const std::uint32_t id : selection_.selected()) {
                const auto it = std::ranges::find(curr_.entities, id, &sim::SnapshotEntity::id);
                if (it != curr_.entities.end() && data_.units.types[it->type].type.worker) {
                    ++workers;
                    if (selection_.selected().size() == 1) {
                        ImGui::Text(T("Villager: %s, carrying %d %s"), task_name(it->task), it->carried,
                                    T(resource_key(it->carry_kind).data()));
                    }
                }
            }
            ImGui::Text(T("%zu units selected (%d villagers)"), selection_.selected().size(), workers);
            std::int32_t hungry = 0;
            std::int32_t no_ammo = 0;
            for (const std::uint32_t id : selection_.selected()) {
                const auto it = std::ranges::find(curr_.entities, id, &sim::SnapshotEntity::id);
                if (it != curr_.entities.end()) {
                    hungry += it->hungry ? 1 : 0;
                    no_ammo += out_of_ammo(*it) ? 1 : 0;
                }
            }
            if (hungry > 0 || no_ammo > 0) {
                ImGui::TextColored(kWarnColor, T("%d hungry · %d out of ammunition: take them next to a supplying building"),
                                   hungry, no_ammo);
            }
            if (selection_.selected().size() == 1) {
                const auto it = std::ranges::find(curr_.entities, selection_.selected().front(), &sim::SnapshotEntity::id);
                if (it != curr_.entities.end()) {
                    const UnitInfo& u = data_.units.types[it->type];
                    ImGui::Text(T("%s · health %d/%d · level %d (%d experience)"), N(u.name), it->hp, it->max_hp,
                                it->level, it->xp);
                    draw_supply_text(*it);
                    draw_care_text(*it);
                    if (u.type.convoy_capacity > 0) {
                        ImGui::Text(T("load %s (of %d)"), stock_text(it->load).c_str(), u.type.convoy_capacity);
                        ImGui::TextDisabled("%s", convoy_text(it->convoy));
                        ImGui::TextDisabled("%s", T("Right-click a camp: convoy route; another store: load"));
                    }
                    if (it->hero_name >= 0 && !data_.engine.hero_names.empty()) {
                        const auto n = static_cast<std::size_t>(it->hero_name) % data_.engine.hero_names.size();
                        ImGui::TextColored({1.0f, 0.8f, 0.2f, 1.0f}, T("Hero: %s"), data_.engine.hero_names[n].c_str());
                    }
                }
            }
            if (ImGui::Button(T("Aggressive"))) {
                sim::Command c = local_command(sim::CommandType::SetStance);
                c.kind = static_cast<std::uint8_t>(sim::Stance::Aggressive);
                issue(std::move(c));
            }
            ImGui::SameLine();
            if (ImGui::Button(T("Hold position"))) {
                sim::Command c = local_command(sim::CommandType::SetStance);
                c.kind = static_cast<std::uint8_t>(sim::Stance::HoldGround);
                issue(std::move(c));
            }
            if (world_->fatigue().enabled()) {
                if (ImGui::Button(T("Normal pace"))) {
                    sim::Command c = local_command(sim::CommandType::SetStance);
                    c.kind = sim::kPaceNormal;
                    issue(std::move(c));
                }
                ImGui::SameLine();
                if (ImGui::Button(T("Forced march"))) {
                    sim::Command c = local_command(sim::CommandType::SetStance);
                    c.kind = sim::kPaceForced;
                    issue(std::move(c));
                }
            }
            if (world_->formation().enabled()) {
                constexpr std::array<std::pair<const char*, sim::FormationKind>, 4> kForms{{
                    {TK("No formation"), sim::FormationKind::None},
                    {TK("Line"), sim::FormationKind::Line},
                    {TK("Column"), sim::FormationKind::Column},
                    {TK("Square"), sim::FormationKind::Square},
                }};
                for (std::size_t i = 0; i < kForms.size(); ++i) {
                    if (i > 0) {
                        ImGui::SameLine();
                    }
                    if (ImGui::Button(T(kForms[i].first))) {
                        sim::Command c = local_command(sim::CommandType::SetStance);
                        c.kind = static_cast<std::uint8_t>(sim::kFormationBase + static_cast<std::uint8_t>(kForms[i].second));
                        issue(std::move(c));
                    }
                }
            }
            if (workers > 0) {
                ImGui::SeparatorText(T("Build"));
                for (std::size_t b = 0; b < data_.buildings.types.size(); ++b) {
                    const BuildingInfo& info = data_.buildings.types[b];
                    const auto type = static_cast<sim::BuildingTypeId>(b);
                    const bool allowed = world_->meets_requirements(local_, type);
                    ImGui::BeginDisabled(!allowed || !affordable(stock, info.type.cost));
                    if (ImGui::Button(std::format("{} ({})", info.name, cost_text(info.type.cost)).c_str())) {
                        placing_ = type;
                    }
                    ImGui::EndDisabled();
                    if (!allowed) {
                        std::string needs;
                        for (const sim::BuildingTypeId r : info.type.required) {
                            needs += (needs.empty() ? "" : ", ") + data_.buildings.types[r].name;
                        }
                        ImGui::SameLine();
                        ImGui::TextDisabled(T("requires %s"), needs.c_str());
                    }
                }
                if (placing_) {
                    ImGui::TextDisabled("%s", T("Click: place · Shift+click: several · right-click or Esc: cancel"));
                }
            }
        } else {
            ImGui::TextDisabled("%s", T("Nothing selected"));
        }
        ImGui::End();
    }

    void draw_building_panel(std::uint32_t id, const sim::Stock& stock) {
        const sim::SnapshotObject* o = find_object(id);
        if (o == nullptr) {
            selected_building_.reset();  // destroyed
            return;
        }
        const BuildingInfo& info = data_.buildings.types[o->type];
        ImGui::Text(T("%s · health %d/%d"), N(info.name), o->hp, info.type.hp);
        if (info.type.beds > 0) {
            std::int32_t patients = 0;
            std::int32_t nurses = 0;
            for (const sim::SnapshotEntity& e : curr_.entities) {
                patients += e.admitted && e.care_post == id ? 1 : 0;
            }
            // Assigned staff (nurses and surgeons; those next to it provide care).
            for (const sim::SnapshotEntity& e : curr_.entities) {
                nurses += e.owner == local_ && e.tending && e.work_building == id ? 1 : 0;
            }
            ImGui::Text(T("beds %d/%d · staff %d/%d · heals up to %d %%"), patients, info.type.beds, nurses,
                        info.type.nurses, info.type.heal_to_percent);
            ImGui::TextDisabled("%s", T("Right-click with wounded: they are admitted; with villagers or surgeons: they tend"));
        }
        if (info.type.store_capacity > 0) {
            ImGui::Text(T("supplies %s (of %d)"), stock_text(o->store).c_str(), info.type.store_capacity);
            ImGui::TextDisabled("%s", T("Filled by pack mules or carts: right-click it with them"));
        } else if (info.type.supplies) {
            ImGui::TextDisabled("%s", T("Supplies nearby troops with rations and ammunition"));
        }
        if (o->fire > 0) {
            ImGui::TextColored({1.0f, 0.5f, 0.1f, 1.0f}, T("On fire (%d %%): right-click with units to put it out"),
                               o->fire * kPercent / data_.engine.world.fire.max_intensity);
        } else if (o->burned) {
            ImGui::TextColored({0.8f, 0.6f, 0.4f, 1.0f}, "%s", T("Burnt out: not working until villagers repair it"));
        } else if (o->complete && o->hp < info.type.hp) {
            ImGui::TextDisabled("%s", T("Damaged: right-click with villagers to repair it (costs wood)"));
        }
        ImGui::TextDisabled("%s", T("Shift + right-click with villagers: dismantle it (leaves rubble)"));
        if (!o->complete) {
            ImGui::ProgressBar(static_cast<float>(o->progress) / static_cast<float>(info.type.build_ticks), {-1.0f, 0.0f},
                               T("under construction"));
            return;
        }
        draw_research(*o, id);
        draw_market(*o, id);
        if (info.type.garrison > 0) {
            ImGui::Text(T("Garrison: %d of %d"), o->garrison, info.type.garrison);
            ImGui::TextDisabled("%s", T("Right-click with troops: garrison it (they cannot be attacked inside)"));
            if (o->garrison > 0 && ImGui::SmallButton(T("Empty the tower"))) {
                sim::Command c = local_command(sim::CommandType::Garrison);
                c.units.clear();
                c.object = id;
                c.kind = sim::kUngarrison;
                issue(std::move(c));
            }
        }
        if (info.type.trains.empty()) {
            return;
        }
        if (o->rally.x >= 0) {
            ImGui::Text(T("Rally point: (%d, %d)"), o->rally.x, o->rally.y);
            ImGui::SameLine();
            if (ImGui::SmallButton(T("Remove"))) {
                sim::Command c = local_command(sim::CommandType::SetRally);
                c.units.clear();
                c.object = id;
                c.kind = sim::kClearRally;
                issue(std::move(c));
            }
        } else {
            ImGui::TextDisabled("%s", T("Right-click the map: rally point"));
        }
        ImGui::SeparatorText(T("Production"));
        for (std::size_t i = 0; i < o->queue.size(); ++i) {
            const UnitInfo& u = data_.units.types[o->queue[i]];
            if (i == 0) {
                ImGui::ProgressBar(static_cast<float>(o->queue_progress) / static_cast<float>(u.type.train_ticks),
                                   {-1.0f, 0.0f}, N(u.name));
            } else {
                ImGui::BulletText("%s", N(u.name));
            }
        }
        const bool full = std::cmp_greater_equal(o->queue.size(), data_.engine.world.economy.queue_capacity);
        // A camp pays with its own store (what was brought by convoy).
        const sim::Stock& pays = info.type.store_capacity > 0 ? o->store : stock;
        if (info.type.store_capacity > 0) {
            ImGui::TextDisabled("%s", T("Paid from the camp's store"));
        }
        for (const sim::UnitTypeId t : info.type.trains) {
            const UnitInfo& u = data_.units.types[t];
            ImGui::BeginDisabled(full || !affordable(pays, u.type.cost));
            if (ImGui::Button(std::format("{} ({})", u.name, cost_text(u.type.cost)).c_str())) {
                sim::Command c = local_command(sim::CommandType::Train);
                c.units.clear();
                c.object = id;
                c.kind = t;
                issue(std::move(c));
            }
            ImGui::EndDisabled();
        }
        ImGui::BeginDisabled(o->queue.empty());
        if (ImGui::Button(T("Cancel the last one (full refund)"))) {
            sim::Command c = local_command(sim::CommandType::CancelTrain);
            c.units.clear();
            c.object = id;
            issue(std::move(c));
        }
        ImGui::EndDisabled();
    }

    // Buildings and resources of the snapshot, plus the placement ghost. The diamonds of
    // different footprints never overlap, so there is no need to sort them.
    void build_objects(const std::optional<sim::TileCoord>& hover) {
        const render::ViewParams& view = data_.engine.view;
        objects_.clear();
        refresh_remembered();
        const auto add_object = [&](const sim::SnapshotObject& o, bool remembered) {
            render::SceneObject so = scene_object(o);
            if (remembered) {
                so.base = shaded(so.base, view.fog_explored_shade_percent);
                so.body = shaded(so.body, view.fog_explored_shade_percent);
                so.tint = shaded(so.tint, view.fog_explored_shade_percent);
                so.fire_permille = 0;  // what is remembered does not burn in view
            }
            objects_.push_back(so);
        };
        for (const sim::SnapshotObject& o : curr_.objects) {
            if (shows_object(o)) {
                add_object(o, false);
            }
        }
        for (const sim::SnapshotObject& o : remembered_objects_) {
            add_object(o, true);
        }
        if (placing_ && hover) {
            const BuildingInfo& info = data_.buildings.types[*placing_];
            const sim::TileCoord origin = ghost_origin(*hover, *placing_);
            const bool can_pay = curr_.players.size() > local_ &&
                                 affordable(curr_.players[local_].stock, info.type.cost);
            render::SceneObject ghost;
            ghost.origin = origin;
            ghost.size = info.type.size;
            ghost.body = can_pay && world_->can_place(*placing_, origin) ? view.ghost_valid_color : view.ghost_invalid_color;
            objects_.push_back(ghost);
            if (art_) {
                // The building itself, translucent and tinted green or red, over the footprint.
                render::SceneObject shape = ghost;
                shape.art = render::SceneObject::Art::Building;
                shape.art_type = *placing_;
                shape.tint = ghost.body;
                objects_.push_back(shape);
            }
        }
    }

    [[nodiscard]] render::SceneObject scene_object(const sim::SnapshotObject& o) const {
        const render::ViewParams& view = data_.engine.view;
        {
            render::SceneObject so;
            so.origin = o.origin;
            so.size = o.size;
            if (o.kind == sim::ObjectKind::Resource) {
                so.body = opaque(data_.nodes.types[o.type].color);
                so.body_percent = view.node_body_percent;
                if (art_) {
                    so.art = render::SceneObject::Art::Node;
                    so.art_type = o.type;
                    // Fixed variant per tile: the forest does not change as the camera moves.
                    constexpr std::uint32_t kVariantMask = 0x7FFF;
                    so.variant = static_cast<std::int32_t>(
                        (static_cast<std::uint32_t>(o.origin.x) * 73856093U ^ static_cast<std::uint32_t>(o.origin.y) * 19349663U) &
                        kVariantMask);
                }
            } else {
                if (art_) {
                    const sim::BuildingType& type = data_.buildings.types[o.type].type;
                    so.art = render::SceneObject::Art::Building;
                    so.art_type = o.type;
                    if (o.owner < data_.engine.player_colors.size()) {
                        so.team = opaque(data_.engine.player_colors[o.owner]);
                    }
                    if (!o.complete && type.build_ticks > 0) {
                        so.build_permille = std::clamp(o.progress * kPermille / type.build_ticks, 0, kPermille);
                    }
                    if (o.burned) {
                        so.tint = shaded(so.tint, view.burned_shade_percent);
                    }
                    if (o.fire > 0 && data_.engine.world.fire.max_intensity > 0) {
                        so.fire_permille = o.fire * kPermille / data_.engine.world.fire.max_intensity;
                    }
                }
                so.base = o.owner < data_.engine.player_colors.size() ? opaque(data_.engine.player_colors[o.owner])
                                                                      : render::Rgba{};
                so.body = opaque(data_.buildings.types[o.type].color);
                if (!o.complete) {
                    so.body = shaded(so.body, view.construction_shade_percent);
                }
                if (o.burned) {
                    so.body = shaded(so.body, view.burned_shade_percent);
                }
                if (o.fire > 0) {
                    // Towards the fire colour in proportion to its intensity.
                    const std::int32_t t = o.fire * kPercent / data_.engine.world.fire.max_intensity;
                    for (std::size_t i = 0; i < 3; ++i) {
                        so.body[i] = static_cast<std::uint8_t>((so.body[i] * (kPercent - t) + view.fire_color[i] * t) /
                                                               kPercent);
                    }
                }
                so.body_percent = view.building_body_percent;
                so.highlighted = selected_building_ == o.id;
                const std::int32_t max_hp = data_.buildings.types[o.type].type.hp;
                if (o.complete && max_hp > 0 && o.hp < max_hp) {
                    so.health_permille = o.hp * kPermille / max_hp;
                }
            }
            return so;
        }
    }

    // --- Scenario editor (F3) ---------------------------------------------------

    void rebuild_world() {
        edit_params_.scenario = editor_->params;
        world_ = std::make_unique<sim::World>(edit_params_);
        world_->write_snapshot(curr_);
        prev_ = curr_;
        remembered_objects_.clear();
    }

    [[nodiscard]] std::optional<sim::TileCoord> mouse_tile(float x, float y) const {
        const sim::TileCoord t = tile_at({x, y});
        return world_->map().contains(t) ? std::optional(t) : std::nullopt;
    }

    // Brush (terrain and height) on a new tile of the stroke.
    void edit_stroke(sim::TileCoord t) {
        if (edit_last_ == t) {
            return;
        }
        edit_last_ = t;
        sim::ScenarioParams& sp = editor_->params;
        if (edit_tool_ == EditTool::Terrain) {
            paint_terrain(sp, t, edit_radius_ - 1, static_cast<sim::TerrainId>(edit_type_));
        } else {
            raise(sp, t, edit_radius_ - 1, edit_lowering_ ? -1 : 1, data_.engine.world.map.elevation_levels - 1);
        }
        edit_stroke_.push_back(t);
    }

    // Place on tile t whatever the tool says, if it fits.
    void edit_place(sim::TileCoord t) {
        sim::ScenarioParams& sp = editor_->params;
        sim::ScenarioPlacement p;
        p.type = static_cast<std::uint8_t>(edit_type_);
        p.owner = static_cast<sim::PlayerId>(std::min(edit_player_, sp.players - 1));
        bool fits = false;
        switch (edit_tool_) {
            case EditTool::Building: {
                p.kind = sim::ScenarioPlacement::Kind::Building;
                p.at = ghost_origin(t, p.type);
                fits = world_->can_place(p.type, p.at);
                break;
            }
            case EditTool::Node: {
                p.kind = sim::ScenarioPlacement::Kind::Node;
                const std::int32_t size = data_.nodes.types[p.type].type.size;
                p.at = {t.x - size / 2, t.y - size / 2};
                fits = world_->can_place_size(size, p.at);
                break;
            }
            case EditTool::Unit:
                p.kind = sim::ScenarioPlacement::Kind::Unit;
                p.at = t;
                fits = world_->movement().grid().passable(t);
                break;
            case EditTool::Terrain:
            case EditTool::Height:
            case EditTool::Erase:
                return;
        }
        if (!fits) {
            edit_status_ = T("It does not fit there");
            return;
        }
        remember_edit();
        sp.placements.push_back(p);
        edit_status_.clear();
        rebuild_world();
    }

    // Mouse events in the editor; true if it has consumed them.
    bool edit_event(const SDL_Event& event, bool ui_mouse) {
        switch (event.type) {
            case SDL_EVENT_MOUSE_BUTTON_DOWN: {
                if (ui_mouse) {
                    return false;
                }
                const auto t = mouse_tile(event.button.x, event.button.y);
                if (!t) {
                    return true;
                }
                if (event.button.button == SDL_BUTTON_RIGHT && edit_tool_ != EditTool::Height) {
                    edit_erase(*t);
                    return true;
                }
                if (edit_tool_ == EditTool::Terrain || edit_tool_ == EditTool::Height) {
                    remember_edit();  // a whole stroke is undone at once
                    edit_painting_ = true;
                    edit_lowering_ = event.button.button == SDL_BUTTON_RIGHT;
                    edit_last_.reset();
                    edit_stroke(*t);
                } else if (edit_tool_ == EditTool::Erase) {
                    edit_erase(*t);
                } else if (event.button.button == SDL_BUTTON_LEFT) {
                    edit_place(*t);
                }
                return true;
            }
            case SDL_EVENT_MOUSE_MOTION:
                if (edit_painting_) {
                    if (const auto t = mouse_tile(event.motion.x, event.motion.y)) {
                        edit_stroke(*t);
                    }
                    return true;
                }
                return false;
            case SDL_EVENT_MOUSE_BUTTON_UP:
                if (edit_painting_) {
                    edit_painting_ = false;
                    edit_stroke_.clear();
                    rebuild_world();  // on release: the world is rebuilt once per stroke
                    return true;
                }
                return false;
            default:
                return false;
        }
    }

    // Undo (F3, improvement): a copy of the scenario before each change; at most
    // kMaxUndo steps back. A new change forgets whatever could be redone.
    static constexpr std::size_t kMaxUndo = 64;
    void remember_edit() {
        edit_undo_.push_back(editor_->params);
        if (edit_undo_.size() > kMaxUndo) {
            edit_undo_.erase(edit_undo_.begin());
        }
        edit_redo_.clear();
    }

    void edit_erase(sim::TileCoord t) {
        sim::ScenarioParams before = editor_->params;
        if (erase_at(editor_->params, t, data_)) {
            edit_undo_.push_back(std::move(before));
            if (edit_undo_.size() > kMaxUndo) {
                edit_undo_.erase(edit_undo_.begin());
            }
            edit_redo_.clear();
            rebuild_world();
        }
    }

    // Undo (undo = true) or redo the last change.
    void edit_history(bool undo) {
        auto& from = undo ? edit_undo_ : edit_redo_;
        auto& to = undo ? edit_redo_ : edit_undo_;
        if (from.empty() || edit_painting_) {
            return;
        }
        to.push_back(std::move(editor_->params));
        editor_->params = std::move(from.back());
        from.pop_back();
        edit_status_.clear();
        rebuild_world();
    }

    void draw_editor(const ImVec2& display, const std::optional<sim::TileCoord>& hover) {
        sim::ScenarioParams& sp = editor_->params;
        if (edit_name_[0] == '\0') {
            std::ranges::copy(editor_->name.base().substr(0, edit_name_.size() - 1), edit_name_.begin());
        }
        ImGui::SetNextWindowPos({display.x - kPanelMarginPx, kPanelMarginPx * 5.0f}, ImGuiCond_FirstUseEver, {1.0f, 0.0f});
        ImGui::Begin(T("Scenario editor"), nullptr, ImGuiWindowFlags_AlwaysAutoResize);
        ImGui::InputText(T("Name"), edit_name_.data(), edit_name_.size());
        int players = sp.players;
        const auto max_players = static_cast<int>(data_.engine.seat_starts.size());
        if (ImGui::SliderInt(T("Players"), &players, 1, max_players)) {
            remember_edit();
            sp.players = players;
            // Whatever belongs to players who are no longer there, out.
            std::erase_if(sp.placements, [&](const sim::ScenarioPlacement& p) {
                return p.kind != sim::ScenarioPlacement::Kind::Node && p.owner >= players;
            });
            rebuild_world();
        }
        ImGui::SeparatorText(T("Tool"));
        constexpr std::array<const char*, 6> kTools{TK("Terrain"), TK("Height"), TK("Resource"), TK("Building"), TK("Unit"), TK("Erase")};
        for (std::size_t i = 0; i < kTools.size(); ++i) {
            if (ImGui::RadioButton(T(kTools[i]), edit_tool_ == static_cast<EditTool>(i))) {
                edit_tool_ = static_cast<EditTool>(i);
                edit_type_ = 0;
            }
            if (i % 3 != 2) {
                ImGui::SameLine();
            }
        }
        const auto type_list = [&](const auto& types) {
            const std::size_t current = std::min<std::size_t>(static_cast<std::size_t>(edit_type_), types.size() - 1);
            if (ImGui::BeginCombo(T("Type"), N(types[current].name))) {
                for (std::size_t i = 0; i < types.size(); ++i) {
                    if (ImGui::Selectable(N(types[i].name), i == current)) {
                        edit_type_ = static_cast<int>(i);
                    }
                }
                ImGui::EndCombo();
            }
        };
        switch (edit_tool_) {
            case EditTool::Terrain:
                type_list(data_.terrain.types);
                ImGui::SliderInt(T("Brush"), &edit_radius_, 1, kMaxBrush);
                ImGui::TextDisabled("%s", T("Drag: paint"));
                break;
            case EditTool::Height:
                ImGui::SliderInt(T("Brush"), &edit_radius_, 1, kMaxBrush);
                ImGui::TextDisabled("%s", T("Left: raise; right: lower"));
                break;
            case EditTool::Node:
                type_list(data_.nodes.types);
                break;
            case EditTool::Building:
            case EditTool::Unit:
                if (edit_tool_ == EditTool::Building) {
                    type_list(data_.buildings.types);
                } else {
                    type_list(data_.units.types);
                }
                edit_player_ = std::min(edit_player_, sp.players - 1);
                ImGui::SliderInt(T("Player"), &edit_player_, 0, sp.players - 1);
                break;
            case EditTool::Erase:
                ImGui::TextDisabled("%s", T("Click: remove what is there"));
                break;
        }
        ImGui::TextDisabled("%s", T("Right (except height): remove"));
        // Always the same line: so the buttons do not move when hovering over the panel.
        if (hover) {
            ImGui::Text(T("Tile %d, %d"), hover->x, hover->y);
        } else {
            ImGui::TextDisabled("%s", T("Tile -"));
        }
        ImGui::Separator();
        ImGui::BeginDisabled(edit_undo_.empty());
        if (ImGui::Button(T("Undo (Ctrl+Z)"))) {
            edit_history(true);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(edit_redo_.empty());
        if (ImGui::Button(T("Redo (Ctrl+Y)"))) {
            edit_history(false);
        }
        ImGui::EndDisabled();
        if (ImGui::Button(T("Save"))) {
            editor_->name.set_base(edit_name_.data());
            edit_status_ = save_scenario();
        }
        ImGui::SameLine();
        if (ImGui::Button(T("Test"))) {
            editor_->name.set_base(edit_name_.data());
            play_requested_ = true;
            back_to_menu_ = true;
        }
        ImGui::SameLine();
        if (ImGui::Button(T("Quit"))) {
            back_to_menu_ = true;
        }
        if (!edit_status_.empty()) {
            ImGui::TextUnformatted(edit_status_.c_str());
        }
        ImGui::End();
        // The stroke in progress, tinted (the world is rebuilt on release).
        for (const sim::TileCoord& t : edit_stroke_) {
            for (std::int32_t y = t.y - edit_radius_ + 1; y <= t.y + edit_radius_ - 1; ++y) {
                for (std::int32_t x = t.x - edit_radius_ + 1; x <= t.x + edit_radius_ - 1; ++x) {
                    if (std::abs(x - t.x) + std::abs(y - t.y) <= edit_radius_ - 1) {
                        tints_.push_back({{x, y}, data_.engine.view.ghost_valid_color});
                    }
                }
            }
        }
        // Ghost of the building to place.
        placing_.reset();
        if (edit_tool_ == EditTool::Building && hover) {
            placing_ = static_cast<sim::BuildingTypeId>(edit_type_);
        }
    }

    // Saves to scenarios/<name>.toml, next to the executable. Returns the message.
    std::string save_scenario() {
        std::string file;
        for (const char c : editor_->name.base()) {
            file += std::isalnum(static_cast<unsigned char>(c)) != 0 ? c : '_';
        }
        if (file.empty()) {
            file = "scenario";
        }
        const auto dir = std::filesystem::path(platform::executable_dir()) / kScenarioDir;
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        const auto path = dir / (file + ".toml");
        std::ofstream out(path, std::ios::binary);
        out << scenario_doc_toml(*editor_, data_);
        if (!out) {
            return T("Could not save (details in realms.log)");
        }
        spdlog::info("Scenario saved to {}", path.string());
        return TF("Saved: {}", path.filename().string());
    }

    // Pose of the figure: walking, the cycle of steps; fighting, according to how long until
    // the blow; working, tool strokes. Each unit, out of phase with the others.
    [[nodiscard]] render::Pose pose_of(const sim::SnapshotEntity& se, bool moving) const {
        const render::ViewParams& view = data_.engine.view;
        constexpr double kMsPerS = 1000.0;
        constexpr std::uint32_t kPhaseSpread = 997;
        const double t_ms = anim_time_s_ * kMsPerS + static_cast<double>(se.id % kPhaseSpread) * view.walk_frame_ms / 3.0;
        if (moving) {
            constexpr std::array<render::Pose, 4> kWalk{render::Pose::StepA, render::Pose::Idle, render::Pose::StepB,
                                                        render::Pose::Idle};
            return kWalk[static_cast<std::size_t>(t_ms / view.walk_frame_ms) % kWalk.size()];
        }
        if (se.has_target && se.type < data_.units.types.size()) {
            const std::int32_t reload = data_.units.types[se.type].type.combat.reload_ticks;
            if (se.cooldown > reload - view.attack_strike_ticks) {
                return render::Pose::Strike;
            }
            if (se.cooldown <= view.attack_windup_ticks) {
                return render::Pose::Act;
            }
            return render::Pose::Idle;
        }
        if (se.task == sim::WorkerTask::Gather || se.task == sim::WorkerTask::Build ||
            se.task == sim::WorkerTask::Demolish) {
            return static_cast<std::int64_t>(t_ms / view.work_frame_ms) % 2 == 0 ? render::Pose::Act
                                                                                  : render::Pose::Strike;
        }
        return render::Pose::Idle;
    }

    void present() {
        build_screen_entities();
        selection_.retain(own_screen_entities_);
        renderer_.begin_frame();

        markers_.clear();
        const render::Vec2 feet{0.0f, art_ ? static_cast<float>(data_.engine.view.unit_pick_lift_px) : 0.0f};
        for (std::size_t i = 0; i < screen_entities_.size(); ++i) {
            const ScreenEntity& e = screen_entities_[i];
            const sim::SnapshotEntity& se = curr_.entities[screen_index_[i]];
            render::Marker m;
            m.screen_pos = e.pos + feet;
            if (art_) {
                m.unit_type = se.type;
                m.pose = pose_of(se, moving_[screen_index_[i]]);
                work_sound(se, m.pose, m.screen_pos);
                const auto f = facing_left_.find(se.id);
                m.mirror = f != facing_left_.end() && f->second;
            }
            m.selected = selection_.is_selected(e.id);
            m.color = opaque(data_.units.types[se.type].color);
            if (se.owner < data_.engine.player_colors.size()) {
                m.owner = opaque(data_.engine.player_colors[se.owner]);
            }
            if (se.carried > 0) {
                m.badge = data_.engine.view.resource_colors[sim::resource_index(se.carry_kind)];
            }
            if (se.max_hp > 0 && (se.hp < se.max_hp || m.selected)) {
                m.health_permille = se.hp * kPermille / se.max_hp;
            }
            m.hero = se.hero_name >= 0;
            markers_.push_back(m);
        }
        build_overlays();
        const std::optional<sim::TileCoord> hover = hovered_tile();
        draw_ui(hover);
        build_objects(hover);
        flush_sounds();

        render::Scene scene;
        scene.map = curr_.map.get();
        scene.camera = camera_;
        scene.screen = renderer_.screen_size();
        scene.objects = objects_;
        scene.markers = markers_;
        scene.hovered_tile = hover;
        scene.time_s = static_cast<float>(anim_time_s_);
        scene.tile_tints = tints_;
        scene.path_points = path_points_;
        if (const std::vector<std::uint8_t>* fog = view_fog()) {
            scene.fog = *fog;
        }
        projectile_points_.clear();
        for (const sim::Position& p : curr_.projectiles) {
            const render::Vec2 t{fixed_to_float(p.x), fixed_to_float(p.y)};
            projectile_points_.push_back(camera_.world_to_screen(proj_.tile_to_world(t)));
        }
        scene.projectiles = projectile_points_;
        if (selection_.has_visible_rect()) {
            const ScreenRect r = selection_.drag_rect();
            scene.drag_rect = render::Rect{r.min, r.max};
        }
        const auto scene_start = SteadyClock::now();
        stats_.scene = renderer_.draw_scene(scene);
        stats_.scene_ms += kSmoothing * (elapsed_ms(scene_start) - stats_.scene_ms);
        const auto submit_start = SteadyClock::now();
        renderer_.end_frame();
        stats_.submit_ms += kSmoothing * (elapsed_ms(submit_start) - stats_.submit_ms);
    }

    const GameData& data_;
    ScenarioDoc* editor_;  // scenario editor (F3); null: a match
    bool art_ = !data_.art.units.empty();  // own art (F1); without it, flat shapes
    // Editor state.
    enum class EditTool : std::uint8_t { Terrain, Height, Node, Building, Unit, Erase };
    EditTool edit_tool_ = EditTool::Terrain;
    int edit_type_ = 0;
    int edit_player_ = 0;
    int edit_radius_ = 1;
    bool edit_painting_ = false;
    std::vector<sim::ScenarioParams> edit_undo_;  // previous states (the last one, the most recent)
    std::vector<sim::ScenarioParams> edit_redo_;
    bool edit_lowering_ = false;
    std::optional<sim::TileCoord> edit_last_;
    std::vector<sim::TileCoord> edit_stroke_;
    sim::WorldParams edit_params_;
    std::string edit_status_;
    std::array<char, 64> edit_name_{};
    bool play_requested_ = false;
    std::optional<SoundDirector> sounds_;  // F2; only with audio and sound data
    std::unordered_map<std::uint32_t, render::Pose> last_pose_;  // to hear each tool stroke
    double anim_time_s_ = 0.0;             // presentation clock (animations)
    std::vector<bool> moving_;             // by index of curr_.entities
    std::unordered_map<std::uint32_t, bool> facing_left_;
    LockstepSession* net_;  // networked match (E2); null: a local match
    AudioSystem* audio_;    // null: no sound
    sim::PlayerId local_;   // player of this machine
    bool net_waiting_ = false;  // this frame, orders from others were missing
    std::string chat_input_;
    platform::Window& window_;
    render::Renderer& renderer_;
    std::unique_ptr<sim::World> world_;  // rebuilt when editing a scenario (F3)
    sim::Snapshot prev_;
    sim::Snapshot curr_;
    render::IsoProjection proj_;
    render::Camera camera_;
    FixedStepClock clock_;
    Selection selection_;
    std::vector<ScreenEntity> screen_entities_;
    std::vector<ScreenEntity> sorted_;
    std::vector<std::size_t> order_;
    std::vector<std::size_t> screen_index_;  // index in curr_.entities of each sorted entity
    std::vector<ScreenEntity> own_screen_entities_;
    std::vector<render::Marker> markers_;
    std::vector<render::SceneObject> objects_;
    std::optional<std::uint32_t> selected_building_;
    std::optional<sim::BuildingTypeId> placing_;
    std::vector<render::TileTint> tints_;
    std::vector<render::Vec2> path_points_;
    std::vector<render::Vec2> projectile_points_;
    std::optional<ReplayRecorder> recorder_;
    std::optional<CrashGuard> crash_guard_;  // after recorder_ and world_: it goes first
    bool desync_reported_ = false;
    std::filesystem::path replay_path_;
    std::optional<ReplayPlayer> player_;
    sim::Tick replay_end_ = 0;
    bool paused_ = false;
    std::size_t speed_index_ = 0;
    // Player whose view is shown (fog of war); without a value, everything.
    std::optional<sim::PlayerId> view_player_;
    std::vector<sim::SnapshotObject> remembered_objects_;  // remembered buildings, not seen now
    std::array<std::vector<std::uint32_t>, 9> groups_;  // control groups 1…9
    AlertTracker alerts_{data_.engine.alerts};
    bool won_ = false;
    bool briefing_open_ = false;  // F4: scenario briefing at the start (the match waits)
    bool back_to_menu_ = false;   // F10 or the end button: back to the menu
    std::string notice_;          // short message on screen
    sim::Tick notice_tick_ = 0;
    bool show_debug_ = false;  // F1
    bool show_help_ = true;    // F2
    bool show_portals_ = false;
    bool show_paths_ = true;
    bool show_flow_ = false;
    FrameStats stats_;
};

}  // namespace

std::optional<LaunchOptions> parse_arguments(int argc, char** argv) {
    LaunchOptions options;
    options.data_dir = std::filesystem::path(platform::executable_dir()) / "data";

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        const bool has_value = i + 1 < argc;
        if (arg == "--headless") {
            options.headless = true;
        } else if (arg == "--data" && has_value) {
            options.data_dir = argv[++i];
        } else if (arg == "--record" && has_value) {
            options.record = argv[++i];
        } else if (arg == "--replay" && has_value) {
            options.replay = argv[++i];
        } else if (arg == "--verify-replay" && has_value) {
            options.verify_replay = argv[++i];
        } else if ((arg == "--ticks" || arg == "--frames") && has_value) {
            const std::string_view value = argv[++i];
            std::int64_t& target = arg == "--ticks" ? options.headless_ticks : options.max_frames;
            if (!parse_count(value, target)) {
                spdlog::error("{} needs a non-negative integer, got '{}'", arg, value);
                return std::nullopt;
            }
        } else if (arg == "--host" && has_value) {
            std::int64_t port = 0;
            if (!parse_count(argv[++i], port) || port > std::numeric_limits<std::uint16_t>::max()) {
                spdlog::error("--host needs a port, got '{}'", argv[i]);
                return std::nullopt;
            }
            options.host_port = static_cast<std::uint16_t>(port);
        } else if (arg == "--players" && has_value) {
            std::int64_t n = 0;
            if (!parse_count(argv[++i], n) || n < 2 || n > std::numeric_limits<std::uint8_t>::max()) {
                spdlog::error("--players needs a number of players, got '{}'", argv[i]);
                return std::nullopt;
            }
            options.net_players = static_cast<std::uint8_t>(n);
        } else if (arg == "--join" && has_value) {
            if (!parse_address(argv[++i], options.join_host, options.join_port)) {
                spdlog::error("--join needs <address>:<port>, got '{}'", argv[i]);
                return std::nullopt;
            }
        } else if (arg == "--report-dir" && has_value) {
            options.report_dir = argv[++i];
        } else if (arg == "--crash-at" && has_value) {
            if (!parse_count(argv[++i], options.crash_at)) {
                spdlog::error("--crash-at needs a tick, got '{}'", argv[i]);
                return std::nullopt;
            }
        } else if (arg == "--load" && has_value) {
            options.load = argv[++i];
        } else if (has_extension(arg, kReplayExtensions)) {
            options.replay = argv[i];  // dragging a replay onto the executable
        } else if (has_extension(arg, kSaveExtensions)) {
            options.load = argv[i];  // dragging a saved game onto the executable
        } else {
            spdlog::error("Argumento no reconocido: '{}'", arg);
            print_usage();
            return std::nullopt;
        }
    }
    return options;
}

int run_headless(const GameData& data, std::int64_t ticks, const std::filesystem::path& record,
                 std::int64_t crash_at) {
    const auto gen_start = SteadyClock::now();
    sim::World world(data.engine.world);
    const double gen_ms = elapsed_ms(gen_start);
    std::optional<ReplayRecorder> recorder;
    if (!record.empty()) {
        recorder.emplace(data.files, data.engine.replay.checkpoint_interval_ticks);
    }
    std::optional<CrashGuard> guard;
    if (recorder) {
        guard.emplace(*recorder, world);
    }
    issue_scenario(data, world, [&](sim::Command c) {
        if (recorder) {
            recorder->issue(world, std::move(c));
        } else {
            world.issue(std::move(c));
        }
    });

    const auto start = SteadyClock::now();
    for (std::int64_t i = 0; i < ticks; ++i) {
        if (i == crash_at) {
            spdlog::warn("--crash-at: crash triggered at tick {}", world.tick());
            std::raise(SIGSEGV);
        }
        world.step();
        if (recorder) {
            recorder->after_step(world);
        }
    }
    const double total_ms = elapsed_ms(start);
    const double per_tick = ticks > 0 ? total_ms / static_cast<double>(ticks) : 0.0;
    spdlog::info("headless: {}x{} map generated in {:.2f} ms", world.map().width(), world.map().height(), gen_ms);
    sim::Snapshot snap;
    world.write_snapshot(snap);
    spdlog::info("headless: {} ticks, {} units, {} objects, {} script orders, {:.3f} ms total, {:.4f} ms/tick",
                 ticks, snap.entities.size(), snap.objects.size(), data.headless_scenario.orders.size(), total_ms,
                 per_tick);
    for (std::size_t p = 0; p < snap.players.size(); ++p) {
        const sim::PlayerState& ps = snap.players[p];
        spdlog::info("headless: player {}: food {} wood {} stone {} gold {} iron {}, population {}/{}", p,
                     ps.stock[0], ps.stock[1], ps.stock[2], ps.stock[3], ps.stock[4], ps.population,
                     ps.population_cap);
    }
    // Stable format: the CI compares it across platforms.
    spdlog::info("state_hash={:016x}", world.state_hash());
    if (recorder) {
        if (const auto saved = save_replay(record, recorder->finish(world)); !saved) {
            spdlog::error("Replay: {}", saved.error());
            return 1;
        }
        spdlog::info("Replay saved to {}", record.string());
    }
    return 0;
}

int run_net_headless(const GameData& data, const LaunchOptions& options) {
    const NetConfig& net = data.engine.net;
    if (options.host_port && options.headless_ticks <= 0) {
        spdlog::error("network: the host needs --ticks (the length of the match)");
        return 2;
    }
    const std::uint64_t hash = data_hash(data.files);
    auto session = options.host_port
                       ? LockstepSession::host(*options.host_port, options.net_players, net.lockstep, hash,
                                               static_cast<sim::Tick>(options.headless_ticks))
                       : LockstepSession::join(options.join_host, options.join_port, net.lockstep, hash);
    if (!session) {
        spdlog::error("red: {}", session.error());
        return 1;
    }
    if (options.host_port) {
        spdlog::info("network: host on port {}, waiting for {} more players", session->port(),
                     options.net_players - 1);
    }
    while (session->state() == LockstepState::Lobby) {
        session->poll(net.poll_wait_ms);
    }
    if (session->state() == LockstepState::Failed) {
        spdlog::error("red: {}", session->error());
        return 1;
    }
    const sim::PlayerId me = session->local_player();
    spdlog::info("network: match of {} players, I am {}, {} ticks", session->players(), me, session->end_tick());

    sim::World world(data.engine.world);
    std::optional<ReplayRecorder> recorder;
    if (!options.record.empty()) {
        recorder.emplace(data.files, data.engine.replay.checkpoint_interval_ticks);
    }
    std::optional<CrashGuard> guard;
    if (recorder) {
        guard.emplace(*recorder, world);
    }
    const auto issue = [&](sim::Command c) {
        if (recorder) {
            recorder->issue(world, std::move(c));
        } else {
            world.issue(std::move(c));
        }
    };
    // Each player their own series: the other's is only known over the network.
    sim::Xoshiro256pp rng(data.engine.world.setup.seed + me);
    const sim::TileCoord map_size{world.map().width(), world.map().height()};
    std::optional<sim::Tick> probed;
    std::int64_t waits = 0;
    const auto start = SteadyClock::now();
    while (world.tick() < session->end_tick() && session->state() == LockstepState::Running) {
        const sim::Tick tick = world.tick();
        if (tick % static_cast<sim::Tick>(net.probe.every_ticks) == 0 && probed != tick) {
            probed = tick;
            sim::Snapshot snap;
            world.write_snapshot(snap);
            for (sim::Command& c : probe_orders(snap, me, net.probe, map_size, rng)) {
                session->submit(std::move(c));
            }
        }
        session->poll(0);
        if (session->begin_tick(world, issue)) {
            world.step();
            if (recorder) {
                recorder->after_step(world);
            }
        } else {
            ++waits;
            session->poll(net.poll_wait_ms);
        }
    }
    session->finish(world);
    while (session->state() == LockstepState::Running) {
        session->poll(net.poll_wait_ms);
    }
    // The last thing (one's own end, what the host forwards) has to go out before closing.
    const auto flush_start = SteadyClock::now();
    while (!session->flushed() && elapsed_ms(flush_start) < net.lockstep.stall_timeout_ms) {
        session->poll(net.poll_wait_ms);
    }
    spdlog::info("network: {} ticks in {:.0f} ms, {} waits for the network, {} hashes compared", world.tick(),
                 elapsed_ms(start), waits, session->hashes_compared());
    spdlog::info("state_hash={:016x}", world.state_hash());
    if (recorder) {
        if (const auto saved = save_replay(options.record, recorder->finish(world)); !saved) {
            spdlog::error("Replay: {}", saved.error());
            return 1;
        }
        spdlog::info("Replay saved to {}", options.record.string());
    }
    if (session->state() != LockstepState::Finished) {
        spdlog::error("red: {}", session->error());
        if (session->desync()) {
            write_crash_report(std::format("network desynchronisation: {}", session->error()));
        }
        return 1;
    }
    spdlog::info("network: all players end with the same hash");
    return 0;
}

int run_verify_replay(const std::filesystem::path& path) {
    const auto replay = load_replay(path);
    if (!replay) {
        spdlog::error("{}", replay.error());
        return 1;
    }
    const auto data = parse_game_data(replay->data);
    if (!data) {
        spdlog::error("Replay data: {}", data.error());
        return 1;
    }
    const auto start = SteadyClock::now();
    const VerifyResult r = verify_replay(*replay, data->engine.world);
    const double ms = elapsed_ms(start);
    spdlog::info("verify: {} orders, {} ticks of {}, {} checkpoints compared in {:.1f} ms", replay->commands.size(),
                 r.ticks, replay->end_tick, r.checkpoints, ms);
    if (!r.ok) {
        spdlog::error("verify: DIVERGENCE at tick {}: expected {:016x}, got {:016x}", *r.diverged_at,
                      r.expected_hash, r.actual_hash);
        return 1;
    }
    // Stable format, like state_hash= in headless.
    spdlog::info("verify: OK state_hash={:016x}", r.actual_hash);
    return 0;
}

namespace {

struct Display {
    std::unique_ptr<platform::Window> window;
    std::unique_ptr<render::Renderer> renderer;
    std::unique_ptr<AudioSystem> audio;  // null: no sound (no device or no data)

    // Outside the match (menus): its music and no ambience.
    void pump_audio(std::int32_t piece) {
        if (audio) {
            audio->music(piece);
            audio->ambient({});
            audio->pump();
        }
    }
};

// With player options (F5), the window opens at their size (or full screen).
std::optional<Display> open_display(const GameData& data, const Options* options = nullptr) {
    const WindowConfig& wc = data.engine.window;
    auto window = platform::Window::create({wc.title, options != nullptr ? options->width : wc.width,
                                            options != nullptr ? options->height : wc.height,
                                            options != nullptr && options->fullscreen});
    if (!window) {
        spdlog::error("{}", window.error());
        return std::nullopt;
    }
    render::RendererDesc desc;
    desc.window = (*window)->handle();
    desc.vsync = wc.vsync;
    desc.view = data.engine.view;
    for (const TerrainInfo& t : data.terrain.types) {
        desc.terrain_colors.push_back(t.color);
    }
    desc.art = &data.art;
    auto renderer = render::Renderer::create(desc);
    if (!renderer) {
        spdlog::error("{}", renderer.error());
        return std::nullopt;
    }
    spdlog::info("Backend GPU: {}", (*renderer)->driver_name());
    Display display{std::move(*window), std::move(*renderer), nullptr};
    // Sound (F2): everything is synthesised here, once. Without a device, in silence.
    if (!data.sound.recipes.empty()) {
        if (auto out = platform::AudioOut::open(data.sound.config.sample_rate, data.sound.config.latency_ms)) {
            const auto start = SteadyClock::now();
            display.audio = std::make_unique<AudioSystem>(data.sound, std::move(*out));
            spdlog::info("Sound: {} recipes and {} pieces synthesised in {:.0f} ms", data.sound.recipes.size(),
                         data.sound.music.size(), elapsed_ms(start));
        } else {
            spdlog::info("Sound: no audio device, silent");
        }
    }
    return display;
}

struct MenuChoice {
    enum class Kind : std::uint8_t { New, Load, Replay, Host, Join, EditNew, Edit, PlayScenario, Campaign, Options, Quit };
    Kind kind = Kind::Quit;
    std::filesystem::path path;
    std::size_t campaign = 0;  // Campaign: which one
};

// What is typed in the menu to play over the network (E2).
struct NetMenu {
    int port = 0;
    std::array<char, 256> address{};  // name or IP of the host
};

// Files with that extension in the replays folder, the most recent first.
std::vector<std::filesystem::path> saved_files(const GameData& data, std::span<const std::string_view> extensions,
                                               std::size_t max) {
    std::vector<std::filesystem::path> out;
    const auto dir = std::filesystem::path(platform::executable_dir()) / data.engine.replay.directory;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (entry.is_regular_file() && has_extension(entry.path().filename().string(), extensions)) {
            out.push_back(entry.path());
        }
    }
    std::ranges::sort(out, std::greater<>{});  // the name carries the date: reverse order = most recent first
    if (out.size() > max) {
        out.resize(max);
    }
    return out;
}

// Scenarios saved by the editor (F3), by name.
std::vector<std::filesystem::path> scenario_files() {
    std::vector<std::filesystem::path> out;
    const auto dir = std::filesystem::path(platform::executable_dir()) / kScenarioDir;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (entry.path().extension() == ".toml") {
            out.push_back(entry.path());
        }
    }
    std::ranges::sort(out);
    return out;
}

std::expected<ScenarioDoc, std::string> read_scenario(const std::filesystem::path& path, const GameData& base) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return std::unexpected(std::format("cannot read {}", path.string()));
    }
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    return parse_scenario_doc(text, base, path.filename().string());
}

// Start menu: new match (seed, rival, fog), load, replays, quit.
MenuChoice run_menu(Display& d, const GameData& base, MatchSettings& settings, NetMenu& net,
                    const std::vector<Campaign>& campaigns) {
    constexpr std::size_t kListed = 8;
    const auto saves = saved_files(base, kSaveExtensions, kListed);
    const auto replays = saved_files(base, kReplayExtensions, kListed);
    const auto& profiles = base.engine.ai_profile_names;
    while (true) {
        d.pump_audio(base.sound.peace_music);
        SDL_Event event;
        while (d.window->poll_event(event)) {
            d.renderer->process_event(event);
            if (d.window->is_close_request(event)) {
                return {};
            }
        }
        d.renderer->begin_frame();
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        ImGui::SetNextWindowPos({display.x * 0.5f, display.y * 0.5f}, ImGuiCond_Always, {0.5f, 0.5f});
        ImGui::Begin(T("Menu"), nullptr,
                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse);
        constexpr float kTitleScale = 2.0f;
        ImGui::SetWindowFontScale(kTitleScale);
        ImGui::TextUnformatted(base.engine.window.title.c_str());
        ImGui::SetWindowFontScale(1.0f);
        MenuChoice choice;
        bool chosen = false;
        ImGui::SeparatorText(T("New game"));
        int seed = static_cast<int>(settings.seed);
        if (ImGui::InputInt(T("Map seed"), &seed)) {
            settings.seed = static_cast<std::uint64_t>(std::max(seed, 0));
        }
        if (ImGui::BeginCombo(T("Opponent (AI)"), N(settings.rival))) {
            for (const std::string& p : profiles) {
                if (ImGui::Selectable(N(p), p == settings.rival)) {
                    settings.rival = p;
                }
            }
            ImGui::EndCombo();
        }
        // Map type (F3): rivers with fords, etc.
        const auto& presets = base.engine.map_presets;
        if (!presets.empty()) {
            const std::string shown = settings.map.empty() ? presets.front().name : settings.map;
            if (ImGui::BeginCombo(T("Map"), N(shown))) {
                for (const MapPreset& p : presets) {
                    if (ImGui::Selectable(N(p.name), p.name == shown)) {
                        settings.map = p.name;
                    }
                }
                ImGui::EndCombo();
            }
        }
        // Season (H2): the one in engine.toml (summer) unless another is chosen.
        const auto& season_names = base.engine.season_names;
        if (static_cast<std::size_t>(base.engine.world.season.start) < season_names.size()) {
            const std::string shown =
                settings.season.empty() ? season_names[base.engine.world.season.start] : settings.season;
            if (ImGui::BeginCombo(T("Season"), N(shown))) {
                for (const std::string& season_name : season_names) {
                    if (ImGui::Selectable(N(season_name), season_name == shown)) {
                        settings.season = season_name;
                    }
                }
                ImGui::EndCombo();
            }
        }
        ImGui::Checkbox(T("Fog of war"), &settings.fog);
        if (ImGui::Button(T("Start"))) {
            choice.kind = MenuChoice::Kind::New;
            chosen = true;
        }
        if (!campaigns.empty()) {
            ImGui::SeparatorText(T("Campaign"));
            for (std::size_t i = 0; i < campaigns.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::Button(campaigns[i].name.get().c_str())) {
                    choice.kind = MenuChoice::Kind::Campaign;
                    choice.campaign = i;
                    chosen = true;
                }
                ImGui::PopID();
            }
        }
        ImGui::SeparatorText(T("Network (2 to 4 players; free seats go to the AI)"));
        ImGui::InputInt(T("Port"), &net.port);
        net.port = std::clamp(net.port, 1, static_cast<int>(std::numeric_limits<std::uint16_t>::max()));
        if (ImGui::Button(T("Host lobby"))) {
            choice.kind = MenuChoice::Kind::Host;
            chosen = true;
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.0f);
        ImGui::InputText("##direccion", net.address.data(), net.address.size());
        ImGui::SameLine();
        if (ImGui::Button(T("Join"))) {
            choice.kind = MenuChoice::Kind::Join;
            chosen = true;
        }
        ImGui::SeparatorText(T("Scenarios (F3)"));
        if (ImGui::Button(T("New scenario from this map"))) {
            choice.kind = MenuChoice::Kind::EditNew;
            chosen = true;
        }
        for (const auto& p : scenario_files()) {
            ImGui::PushID(p.string().c_str());
            if (ImGui::SmallButton(T("Play"))) {
                choice = {MenuChoice::Kind::PlayScenario, p};
                chosen = true;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(T("Edit"))) {
                choice = {MenuChoice::Kind::Edit, p};
                chosen = true;
            }
            ImGui::SameLine();
            ImGui::TextUnformatted(p.stem().string().c_str());
            ImGui::PopID();
        }
        ImGui::SeparatorText(TF("Load saved game ({} during a game)", key_label(KeyAction::QuickSave)).c_str());
        if (saves.empty()) {
            ImGui::TextDisabled("%s", T("None yet"));
        }
        for (const auto& p : saves) {
            if (ImGui::Selectable(p.filename().string().c_str())) {
                choice = {MenuChoice::Kind::Load, p};
                chosen = true;
            }
        }
        ImGui::SeparatorText(T("Watch a replay"));
        if (replays.empty()) {
            ImGui::TextDisabled("%s", T("None yet"));
        }
        for (const auto& p : replays) {
            if (ImGui::Selectable(p.filename().string().c_str())) {
                choice = {MenuChoice::Kind::Replay, p};
                chosen = true;
            }
        }
        ImGui::Separator();
        if (ImGui::Button(T("Options"))) {
            choice.kind = MenuChoice::Kind::Options;
            chosen = true;
        }
        ImGui::SameLine();
        if (ImGui::Button(T("Quit"))) {
            choice.kind = MenuChoice::Kind::Quit;
            chosen = true;
        }
        ImGui::End();
        d.renderer->end_frame();
        if (chosen) {
            return choice;
        }
    }
}

// Lobby of a networked match. The host sees who is there, chooses how many seats
// the match has (those nobody takes, for the AI) and starts; the guest waits.
// Returns the match data on starting, or nothing if it is left or fails.
std::optional<GameData> run_lobby(Display& d, const GameData& base, MatchSettings settings, LockstepSession& net) {
    const auto& profiles = base.engine.ai_profile_names;
    const auto max_seats = static_cast<int>(
        std::min<std::size_t>(base.engine.seat_starts.size(), static_cast<std::size_t>(base.engine.net.lockstep.max_players)));
    int seats = 2;
    std::string chat_input;
    while (true) {
        d.pump_audio(base.sound.peace_music);
        SDL_Event event;
        while (d.window->poll_event(event)) {
            d.renderer->process_event(event);
            if (d.window->is_close_request(event)) {
                return std::nullopt;
            }
        }
        net.poll(0);
        if (net.state() == LockstepState::Running && !net.is_host()) {
            auto data = with_match_settings_text(base, net.settings());
            if (!data) {
                spdlog::error("Host settings: {}", data.error());
                return std::nullopt;
            }
            return std::move(*data);
        }
        d.renderer->begin_frame();
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        ImGui::SetNextWindowPos({display.x * 0.5f, display.y * 0.5f}, ImGuiCond_Always, {0.5f, 0.5f});
        ImGui::SetNextWindowSize({display.x * 0.5f, display.y * 0.6f}, ImGuiCond_Always);
        ImGui::Begin(T("Lobby"), nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize);
        bool leave = false;
        std::optional<GameData> started;
        if (net.state() == LockstepState::Failed) {
            ImGui::TextColored(kWarnColor, "%s", net.error().c_str());
        } else if (net.is_host()) {
            ImGui::Text(T("Lobby open on port %u. Others join with this computer's IP and that port."),
                        static_cast<unsigned>(net.port()));
            ImGui::Text(T("Players connected: %u (including you)"), static_cast<unsigned>(net.connected()));
            seats = std::clamp(seats, std::max<int>(2, net.connected()), max_seats);
            ImGui::SliderInt(T("Seats"), &seats, std::max<int>(2, net.connected()), max_seats);
            for (int i = 0; i < seats; ++i) {
                ImGui::BulletText(T("Seat %d: %s"), i,
                                  i < net.connected() ? T("human") : TF("AI {}", N(settings.rival)).c_str());
            }
            ImGui::Text(T("Seed %llu, map %s, fog %s"), static_cast<unsigned long long>(settings.seed),
                        settings.map.empty() ? T("default") : N(settings.map), settings.fog ? T("yes") : T("no"));
            ImGui::BeginDisabled(net.connected() < 2);
            if (ImGui::Button(T("Start"))) {
                settings.seats.assign(static_cast<std::size_t>(seats), "ai");
                for (std::size_t i = 0; i < net.connected(); ++i) {
                    settings.seats[i] = "human";
                }
                auto data = with_match_settings(base, settings);
                if (!data) {
                    spdlog::error("Match settings: {}", data.error());
                } else {
                    const auto it = std::ranges::find(profiles, settings.rival);
                    net.start(match_settings_toml(settings), static_cast<std::uint8_t>(it - profiles.begin()));
                    started = std::move(*data);
                }
            }
            ImGui::EndDisabled();
        } else {
            if (net.joining()) {
                ImGui::TextUnformatted("Connecting to the host...");
            } else {
                ImGui::Text(T("Connected. Players in the lobby: %u. The host starts the game."),
                            static_cast<unsigned>(net.connected()));
            }
        }
        ImGui::SameLine();
        if (ImGui::Button(T("Leave the lobby"))) {
            leave = true;
        }
        ImGui::SeparatorText(T("Chat"));
        ImGui::BeginChild("chat");
        draw_chat(net, base, chat_input);
        ImGui::EndChild();
        ImGui::End();
        d.renderer->end_frame();
        if (started) {
            return started;
        }
        if (leave) {
            return std::nullopt;
        }
    }
}

}  // namespace

int run_windowed(const GameData& data, std::int64_t max_frames, const Replay* replay, const Replay* resume) {
    auto display = open_display(data);
    if (!display) {
        return 1;
    }
    WindowedGame game(data, *display->window, *display->renderer, replay, resume, nullptr, display->audio.get());
    return game.run(max_frames);
}

int run_net_windowed(const GameData& base, const LaunchOptions& options) {
    const std::uint64_t hash = data_hash(base.files);
    const auto& cfg = base.engine.net.lockstep;
    auto session = options.host_port ? LockstepSession::host(*options.host_port, 0, cfg, hash, 0)
                                     : LockstepSession::join(options.join_host, options.join_port, cfg, hash);
    if (!session) {
        spdlog::error("red: {}", session.error());
        return 1;
    }
    // No windowed lobby: the host starts as soon as everyone is there, all human.
    MatchSettings settings;
    settings.seed = base.engine.world.map.seed;
    settings.fog = base.engine.world.vision.enabled;
    settings.rival = base.engine.ai_profile_names.front();
    settings.seats.assign(options.net_players, "human");
    const auto start = SteadyClock::now();
    while (session->state() == LockstepState::Lobby && elapsed_ms(start) < cfg.lobby_timeout_ms) {
        session->poll(base.engine.net.poll_wait_ms);
        if (session->is_host() && session->connected() == options.net_players) {
            session->start(match_settings_toml(settings), 0);
        }
    }
    if (session->state() != LockstepState::Running) {
        spdlog::error("red: {}", session->error().empty() ? "the players did not gather" : session->error());
        return 1;
    }
    auto data = with_match_settings_text(base, session->settings());
    if (!data) {
        spdlog::error("network: host settings: {}", data.error());
        return 1;
    }
    auto display = open_display(*data);
    if (!display) {
        return 1;
    }
    WindowedGame game(*data, *display->window, *display->renderer, nullptr, nullptr, &*session, display->audio.get());
    const int code = game.run(options.max_frames);
    spdlog::info("network: player {}, tick {}, state {}", session->local_player(), game.tick(),
                 session->state() == LockstepState::Running ? "in a match" : session->error());
    // The other side closing first is normal at the end of a smoke test; a
    // desynchronisation is not.
    return session->desync() ? 1 : code;
}

// --- Options (F5) -------------------------------------------------------------------

std::string read_text(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

std::filesystem::path options_path() {
    return std::filesystem::path(platform::executable_dir()) / kOptionsFile;
}

// Those of data/ and, on top, the player's. If the player's cannot be read, a warning is given and
// the game is played with those of data/.
std::optional<Options> load_options(const std::filesystem::path& data_dir) {
    const auto defaults_path = data_dir / kOptionsFile;
    auto defaults = parse_options(read_text(defaults_path), nullptr, defaults_path.string());
    if (!defaults) {
        spdlog::error("Options: {}", defaults.error());
        return std::nullopt;
    }
    if (!std::filesystem::exists(options_path())) {
        return std::move(*defaults);
    }
    auto mine = parse_options(read_text(options_path()), &*defaults, options_path().string());
    if (!mine) {
        spdlog::warn("Player options: {}; the default ones are used", mine.error());
        return std::move(*defaults);
    }
    return std::move(*mine);
}

void save_options(const Options& o) {
    std::ofstream out(options_path(), std::ios::binary);
    out << options_toml(o);
    if (!out) {
        spdlog::warn("Could not save the options to {}", options_path().string());
    }
}

// Applies language, keys, volume and screen.
void apply_options(const Options& o, Display& d, const std::filesystem::path& data_dir) {
    if (auto r = set_language(data_dir, o.language); !r) {
        spdlog::warn("Language: {}", r.error());
    }
    for (std::size_t i = 0; i < kKeyActionCount; ++i) {
        const std::int32_t code = platform::scancode_from_name(o.keys[i]);
        if (code < 0) {
            spdlog::warn("Options: the key \"{}\" of {} does not exist; the previous one stays", o.keys[i], kKeyActionIds[i]);
            continue;
        }
        key_codes()[i] = code;
    }
    std::array<std::int32_t, 8> scroll{};
    std::copy_n(key_codes().begin(), scroll.size(), scroll.begin());
    d.window->set_scroll_keys(scroll);
    if (d.audio) {
        constexpr float kPercentF = 100.0f;
        d.audio->mixer.set_gains(static_cast<float>(o.master_percent) / kPercentF,
                                 static_cast<float>(o.effects_percent) / kPercentF,
                                 static_cast<float>(o.music_percent) / kPercentF);
    }
    d.window->set_fullscreen(o.fullscreen);
    if (!o.fullscreen) {
        d.window->set_size(o.width, o.height);
    }
}

// Options screen. Returns the new ones if they are saved; nothing if it goes back without saving.
std::optional<Options> run_options_menu(Display& d, const GameData& base, Options o,
                                        const std::filesystem::path& data_dir) {
    const auto languages = available_languages(data_dir);
    static constexpr std::array<const char*, kKeyActionCount> kLabels{
        TK("Camera: left"), TK("Camera: right"), TK("Camera: up"), TK("Camera: down"),
        TK("Camera: left (alternative)"), TK("Camera: right (alternative)"), TK("Camera: up (alternative)"),
        TK("Camera: down (alternative)"), TK("Go to the last alert"), TK("Save the game"), TK("Back to menu"),
        TK("Debug data"), TK("Help"),
    };
    std::optional<std::size_t> capturing;  // action waiting for its new key
    while (true) {
        d.pump_audio(base.sound.peace_music);
        SDL_Event event;
        while (d.window->poll_event(event)) {
            d.renderer->process_event(event);
            if (d.window->is_close_request(event)) {
                return std::nullopt;
            }
            if (capturing && event.type == SDL_EVENT_KEY_DOWN) {
                if (event.key.scancode != SDL_SCANCODE_ESCAPE) {
                    o.keys[*capturing] = platform::scancode_name(static_cast<std::int32_t>(event.key.scancode));
                }
                capturing.reset();
            }
        }
        d.renderer->begin_frame();
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        ImGui::SetNextWindowPos({display.x * 0.5f, display.y * 0.5f}, ImGuiCond_Always, {0.5f, 0.5f});
        ImGui::Begin(T("Options"), nullptr,
                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse);
        std::optional<Options> result;
        bool back = false;
        ImGui::SeparatorText(T("Language"));
        const auto current = std::ranges::find(languages, o.language, &LanguageInfo::code);
        if (ImGui::BeginCombo(T("Language"), current != languages.end() ? current->name.c_str() : o.language.c_str())) {
            for (const LanguageInfo& l : languages) {
                if (ImGui::Selectable(l.name.c_str(), l.code == o.language)) {
                    o.language = l.code;
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SeparatorText(T("Display"));
        ImGui::Checkbox(T("Fullscreen"), &o.fullscreen);
        const std::string size = std::format("{} x {}", o.width, o.height);
        ImGui::BeginDisabled(o.fullscreen);
        if (ImGui::BeginCombo(T("Window size"), size.c_str())) {
            for (const auto& [w, h] : o.resolutions) {
                if (ImGui::Selectable(std::format("{} x {}", w, h).c_str(), w == o.width && h == o.height)) {
                    o.width = w;
                    o.height = h;
                }
            }
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
        ImGui::SeparatorText(T("Volume"));
        constexpr int kMaxPercent = 100;
        ImGui::SliderInt(T("Master"), &o.master_percent, 0, kMaxPercent, "%d %%");
        ImGui::SliderInt(T("Effects"), &o.effects_percent, 0, kMaxPercent, "%d %%");
        ImGui::SliderInt(T("Music"), &o.music_percent, 0, kMaxPercent, "%d %%");
        ImGui::SeparatorText(T("Keys"));
        if (ImGui::BeginTable("keys", 2, ImGuiTableFlags_SizingFixedFit)) {
            for (std::size_t i = 0; i < kKeyActionCount; ++i) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(T(kLabels[i]));
                ImGui::TableNextColumn();
                ImGui::PushID(static_cast<int>(i));
                const std::string label = capturing == i ? std::string(T("Press a key (Esc: keep it)")) : o.keys[i];
                if (ImGui::Button(label.c_str())) {
                    capturing = i;
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        ImGui::Separator();
        if (ImGui::Button(T("Save"))) {
            result = o;
        }
        ImGui::SameLine();
        if (ImGui::Button(T("Back without saving"))) {
            back = true;
        }
        ImGui::End();
        d.renderer->end_frame();
        if (result || back) {
            return result;
        }
    }
}

// Campaign progress: next to the executable, like the replays.
std::filesystem::path progress_path() {
    return std::filesystem::path(platform::executable_dir()) / kCampaignFile;
}

CampaignProgress load_progress() {
    std::ifstream in(progress_path(), std::ios::binary);
    return parse_progress(std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()});
}

void save_progress(const CampaignProgress& p) {
    std::ofstream out(progress_path(), std::ios::binary);
    out << progress_toml(p);
    if (!out) {
        spdlog::warn("Could not save the campaign progress to {}", progress_path().string());
    }
}

// Chapter chosen on a campaign's screen, with its scenario and its rival.
struct ChapterPick {
    std::size_t chapter = 0;
    ScenarioDoc doc;
    std::string rival;
};

// A campaign's screen (F4): chapters (the locked ones, in grey), and for the chosen one its
// date, briefing, historical note and sources; rival and "Play". Nothing if it goes back to the menu.
std::optional<ChapterPick> run_campaign_menu(Display& d, const GameData& base, const Campaign& c,
                                             const CampaignProgress& progress, std::size_t& selected) {
    // Scenarios read once: the briefing comes from them.
    std::vector<std::expected<ScenarioDoc, std::string>> docs;
    for (const CampaignChapter& ch : c.chapters) {
        docs.push_back(read_scenario(c.dir / ch.scenario, base));
    }
    std::vector<std::string> rivals;
    for (const CampaignChapter& ch : c.chapters) {
        rivals.push_back(ch.rival.empty() ? base.engine.ai_profile_names.front() : ch.rival);
    }
    const auto& profiles = base.engine.ai_profile_names;
    while (true) {
        d.pump_audio(base.sound.peace_music);
        SDL_Event event;
        while (d.window->poll_event(event)) {
            d.renderer->process_event(event);
            if (d.window->is_close_request(event)) {
                return std::nullopt;
            }
        }
        d.renderer->begin_frame();
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        constexpr float kShare = 0.85f;
        ImGui::SetNextWindowPos({display.x * 0.5f, display.y * 0.5f}, ImGuiCond_Always, {0.5f, 0.5f});
        ImGui::SetNextWindowSize({display.x * kShare, display.y * kShare}, ImGuiCond_Always);
        ImGui::Begin(c.name.get().c_str(), nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize);
        std::optional<ChapterPick> pick;
        bool back = false;
        constexpr float kListShare = 0.28f;
        ImGui::BeginChild("capitulos", {ImGui::GetContentRegionAvail().x * kListShare, 0.0f}, ImGuiChildFlags_Borders);
        ImGui::TextWrapped("%s", c.intro.get().c_str());
        ImGui::Separator();
        for (std::size_t i = 0; i < c.chapters.size(); ++i) {
            const bool open = progress.unlocked(c, i);
            const bool done = progress.has_won(c.id, c.chapters[i].id);
            const std::string label = std::format("{}. {}{}", i + 1, c.chapters[i].title.get(), done ? T(" (completed)") : "");
            ImGui::BeginDisabled(!open);
            if (ImGui::Selectable(label.c_str(), selected == i)) {
                selected = i;
            }
            ImGui::EndDisabled();
        }
        ImGui::Separator();
        if (ImGui::Button(T("Back to menu"))) {
            back = true;
        }
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginChild("detalle", {0.0f, 0.0f}, ImGuiChildFlags_Borders);
        const CampaignChapter& ch = c.chapters[selected];
        constexpr float kTitleScale = 1.5f;
        ImGui::SetWindowFontScale(kTitleScale);
        ImGui::TextUnformatted(ch.title.get().c_str());
        ImGui::SetWindowFontScale(1.0f);
        ImGui::TextDisabled("%s", ch.date.get().c_str());
        const auto& doc = docs[selected];
        if (!doc) {
            ImGui::TextColored({1.0f, 0.35f, 0.3f, 1.0f}, "%s", doc.error().c_str());
        } else {
            ImGui::SeparatorText(T("Briefing"));
            ImGui::TextWrapped("%s", doc->briefing.get().c_str());
        }
        ImGui::SeparatorText(T("Historical note"));
        ImGui::TextWrapped("%s", ch.history.get().c_str());
        ImGui::SeparatorText(T("Sources (literal quotes)"));
        for (const CampaignSource& s : ch.sources) {
            ImGui::TextWrapped("\"%s\"", s.quote.c_str());
            ImGui::TextDisabled("%s · %s", s.work.get().c_str(), s.url.c_str());
            ImGui::Spacing();
        }
        ImGui::Separator();
        if (ImGui::BeginCombo(T("Opponent (AI)"), N(rivals[selected]))) {
            for (const std::string& p : profiles) {
                if (ImGui::Selectable(N(p), p == rivals[selected])) {
                    rivals[selected] = p;
                }
            }
            ImGui::EndCombo();
        }
        ImGui::BeginDisabled(!doc || !progress.unlocked(c, selected));
        if (ImGui::Button(T("Play this chapter"))) {
            pick = ChapterPick{selected, *doc, rivals[selected]};
        }
        ImGui::EndDisabled();
        ImGui::EndChild();
        ImGui::End();
        d.renderer->end_frame();
        if (back) {
            return std::nullopt;
        }
        if (pick) {
            return pick;
        }
    }
}

int run_interactive(const GameData& base, const std::filesystem::path& data_dir) {
    std::optional<Options> options = load_options(data_dir);
    auto display = open_display(base, options ? &*options : nullptr);
    if (!display) {
        return 1;
    }
    if (options) {
        apply_options(*options, *display, data_dir);
    }
    MatchSettings settings;
    settings.seed = base.engine.world.map.seed;
    settings.fog = base.engine.world.vision.enabled;
    if (!base.engine.world.ai_players.empty()) {
        settings.rival = base.engine.ai_profile_names[base.engine.world.ai_players.front().profile];
    }
    NetMenu net_menu;
    net_menu.port = base.engine.net.default_port;
    std::ranges::copy(base.engine.net.default_address.substr(0, net_menu.address.size() - 1),
                      net_menu.address.begin());
    std::vector<std::string> campaign_errors;
    const std::vector<Campaign> campaigns = load_campaigns(data_dir, campaign_errors);
    for (const std::string& e : campaign_errors) {
        spdlog::error("Campaign: {}", e);
    }
    CampaignProgress progress = load_progress();
    std::size_t chapter_selected = 0;
    while (true) {
        const MenuChoice choice = run_menu(*display, base, settings, net_menu, campaigns);
        std::optional<GameData> data;
        std::optional<Replay> recorded;
        std::optional<LockstepSession> net;
        std::optional<ScenarioDoc> editing;
        switch (choice.kind) {
            case MenuChoice::Kind::Quit:
                return 0;
            case MenuChoice::Kind::Options:
                if (!options) {
                    continue;  // without data/options.toml there is nothing to start from (already warned)
                }
                if (auto changed = run_options_menu(*display, base, *options, data_dir)) {
                    options = std::move(changed);
                    save_options(*options);
                    apply_options(*options, *display, data_dir);
                }
                continue;
            case MenuChoice::Kind::Campaign: {
                // Chapter by chapter until back to the menu; winning one unlocks the next.
                const Campaign& c = campaigns[choice.campaign];
                chapter_selected = std::min(chapter_selected, c.chapters.size() - 1);
                while (auto pick = run_campaign_menu(*display, base, c, progress, chapter_selected)) {
                    const CampaignChapter& ch = c.chapters[pick->chapter];
                    MatchSettings chapter_settings = settings;
                    chapter_settings.rival = pick->rival;
                    chapter_settings.fog = ch.fog;
                    auto d = with_scenario(base, pick->doc, chapter_settings);
                    if (!d) {
                        spdlog::error("Chapter {}: {}", ch.id, d.error());
                        continue;
                    }
                    WindowedGame game(*d, *display->window, *display->renderer, nullptr, nullptr, nullptr,
                                      display->audio.get());
                    game.run(0);
                    if (game.won()) {
                        progress.mark_won(c.id, ch.id);
                        save_progress(progress);
                        chapter_selected = std::min(pick->chapter + 1, c.chapters.size() - 1);
                    }
                    if (!game.back_to_menu()) {
                        return 0;  // window closed
                    }
                }
                continue;
            }
            case MenuChoice::Kind::EditNew:
            case MenuChoice::Kind::Edit:
            case MenuChoice::Kind::PlayScenario: {
                if (choice.kind == MenuChoice::Kind::EditNew) {
                    // Starting point: the map generated with the menu settings.
                    auto gen = with_match_settings(base, settings);
                    if (!gen) {
                        spdlog::error("Match settings: {}", gen.error());
                        continue;
                    }
                    const sim::World world(gen->engine.world);
                    editing = scenario_from_world(world, "New scenario",
                                                  static_cast<std::int32_t>(gen->engine.world.setup.starts.size()));
                } else {
                    auto doc = read_scenario(choice.path, base);
                    if (!doc) {
                        spdlog::error("{}", doc.error());
                        continue;
                    }
                    editing = std::move(*doc);
                }
                if (choice.kind == MenuChoice::Kind::PlayScenario) {
                    auto d = with_scenario(base, *editing, settings);
                    if (!d) {
                        spdlog::error("Scenario: {}", d.error());
                        continue;
                    }
                    data = std::move(*d);
                    editing.reset();
                    break;
                }
                // Editor: the data with all the seats (colours of up to four players).
                ScenarioDoc all = *editing;
                all.params.players = static_cast<std::int32_t>(base.engine.seat_starts.size());
                auto d = with_scenario(base, all, settings);
                if (!d) {
                    spdlog::error("Scenario: {}", d.error());
                    continue;
                }
                data = std::move(*d);
                break;
            }
            case MenuChoice::Kind::Host:
            case MenuChoice::Kind::Join: {
                const std::uint64_t hash = data_hash(base.files);
                const auto port = static_cast<std::uint16_t>(net_menu.port);
                auto session = choice.kind == MenuChoice::Kind::Host
                                   ? LockstepSession::host(port, 0, base.engine.net.lockstep, hash, 0)
                                   : LockstepSession::join(net_menu.address.data(), port, base.engine.net.lockstep, hash);
                if (!session) {
                    spdlog::error("Red: {}", session.error());
                    continue;
                }
                net.emplace(std::move(*session));
                auto d = run_lobby(*display, base, settings, *net);
                if (!d) {
                    continue;
                }
                data = std::move(*d);
                break;
            }
            case MenuChoice::Kind::New: {
                auto d = with_match_settings(base, settings);
                if (!d) {
                    spdlog::error("Match settings: {}", d.error());
                    continue;
                }
                data = std::move(*d);
                break;
            }
            case MenuChoice::Kind::Load:
            case MenuChoice::Kind::Replay: {
                auto r = load_replay(choice.path);
                if (!r) {
                    spdlog::error("{}", r.error());
                    continue;
                }
                auto d = parse_game_data(r->data);
                if (!d) {
                    spdlog::error("Data of {}: {}", choice.path.string(), d.error());
                    continue;
                }
                recorded = std::move(*r);
                data = std::move(*d);
                break;
            }
        }
        const bool is_replay = choice.kind == MenuChoice::Kind::Replay;
        const bool is_load = choice.kind == MenuChoice::Kind::Load;
        try {
            WindowedGame game(*data, *display->window, *display->renderer, is_replay ? &*recorded : nullptr,
                              is_load ? &*recorded : nullptr, net ? &*net : nullptr, display->audio.get(),
                              editing ? &*editing : nullptr);
            game.run(0);
            if (!game.back_to_menu()) {
                return 0;  // window closed
            }
            // Editor: "Test" plays the scenario as it is.
            if (editing && game.play_requested()) {
                auto d = with_scenario(base, *editing, settings);
                if (!d) {
                    spdlog::error("Scenario: {}", d.error());
                    continue;
                }
                WindowedGame trial(*d, *display->window, *display->renderer, nullptr, nullptr, nullptr,
                                   display->audio.get());
                trial.run(0);
                if (!trial.back_to_menu()) {
                    return 0;
                }
            }
        } catch (const std::exception& e) {
            spdlog::error("{}", e.what());  // e.g. a saved game that does not replay
        }
    }
}

int run_load(const std::filesystem::path& path, std::int64_t max_frames) {
    const auto save = load_replay(path);
    if (!save) {
        spdlog::error("{}", save.error());
        return 1;
    }
    const auto data = parse_game_data(save->data);
    if (!data) {
        spdlog::error("Saved game data: {}", data.error());
        return 1;
    }
    spdlog::info("Loading {}: {} ticks", path.string(), save->end_tick);
    return run_windowed(*data, max_frames, nullptr, &*save);
}

int run_replay(const std::filesystem::path& path, std::int64_t max_frames) {
    const auto replay = load_replay(path);
    if (!replay) {
        spdlog::error("{}", replay.error());
        return 1;
    }
    const auto data = parse_game_data(replay->data);
    if (!data) {
        spdlog::error("Replay data: {}", data.error());
        return 1;
    }
    spdlog::info("Replay {}: {} orders, {} ticks", path.string(), replay->commands.size(), replay->end_tick);
    return run_windowed(*data, max_frames, &*replay);
}

}  // namespace realms::game
