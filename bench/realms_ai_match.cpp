// Tourney between AI profiles without a window: measures whether one profile plays better than another.
//
// Each pair of matches uses the same seed (map and setup) with the sides
// swapped, so that the advantage of a start does not count. Whoever defeats the
// rival before the tick limit wins; if nobody manages it, the one with more
// living value wins on points (cost of their units and of their finished buildings; what is
// saved does not count) and, with the same value, it is a draw. Everything is
// deterministic: the same tourney gives the same result on any machine.
//
// Usage: realms_ai_match --data <folder> --a <profile> --b <profile> [--games N] [--ticks T]
//                   [--min-win-percent P] [--min-both-sides N] [--trace SECONDS]
// With --min-win-percent, it exits with code 1 if A wins less than P % of the matches.
// Each map is played twice, once from each side. On many maps the same
// side wins whoever plays it (the map decides, not the AI: D4). That is why the
// maps an AI wins from both sides are also counted; with --min-both-sides N, it exits with
// code 1 if A does not win at least N such maps or does not win at least twice as many as B (with
// 20 maps, the weaker one wins some out of pure chaos: demanding zero was fragile).
// With --symmetric, each generated map is played mirrored through the centre (a scenario with
// both halves equal): it separates what the map decides from what the AI decides.
// With --trace, every so many seconds of play it prints the state of each player
// (villagers, army, baggage, camps, hunger, store): to understand why
// a profile wins or loses.

#include <charconv>
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "game/config.hpp"
#include "game/scenario.hpp"
#include "sim/world.hpp"

namespace {

bool parse_arg(std::string_view value, std::int64_t& out) {
    const auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), out);
    return ec == std::errc{} && end == value.data() + value.size() && out >= 0;
}

int usage() {
    std::fprintf(stderr,
                 "Usage: realms_ai_match --data <folder> --a <profile> --b <profile> [--games N] [--ticks T] "
                 "[--min-win-percent P] [--min-both-sides N] [--symmetric] [--trace SECONDS]\n");
    return 2;
}

constexpr std::int64_t kPercent = 100;
constexpr std::int64_t kSecondsPerMinute = 60;

std::int64_t cost_sum(const realms::sim::Stock& cost) {
    std::int64_t sum = 0;
    for (const std::int32_t c : cost) {
        sum += c;
    }
    return sum;
}

// Living value of a player: cost of their units and of their finished buildings.
std::int64_t live_value(const realms::sim::World& world, const realms::sim::WorldParams& params,
                        realms::sim::PlayerId p) {
    realms::sim::Snapshot s;
    world.write_snapshot(s);
    std::int64_t value = 0;
    for (const auto& e : s.entities) {
        value += e.owner == p ? cost_sum(params.unit_types[e.type].cost) : 0;
    }
    for (const auto& o : s.objects) {
        if (o.kind == realms::sim::ObjectKind::Building && o.owner == p && o.complete) {
            value += cost_sum(params.building_types[o.type].cost);
        }
    }
    return value;
}

// One line per player with what matters to understand the match.
void trace(const realms::sim::World& world, const realms::sim::WorldParams& params, char a_or_b0, std::int64_t t) {
    realms::sim::Snapshot s;
    world.write_snapshot(s);
    for (realms::sim::PlayerId p = 0; p < 2; ++p) {
        std::int64_t villagers = 0;
        std::int64_t army = 0;
        std::int64_t carriers = 0;
        std::int64_t hungry = 0;
        std::int64_t no_ammo = 0;
        for (const auto& e : s.entities) {
            if (e.owner != p) {
                continue;
            }
            const realms::sim::UnitType& u = params.unit_types[e.type];
            villagers += u.worker ? 1 : 0;
            carriers += u.convoy_capacity > 0 ? 1 : 0;
            army += !u.worker && u.convoy_capacity == 0 ? 1 : 0;
            hungry += e.hungry ? 1 : 0;
            no_ammo += u.supply.ammo > 0 && e.ammo <= 0 ? 1 : 0;
        }
        std::int64_t camps = 0;
        std::int64_t camp_store = 0;
        std::int64_t buildings = 0;
        for (const auto& o : s.objects) {
            if (o.kind != realms::sim::ObjectKind::Building || o.owner != p) {
                continue;
            }
            ++buildings;
            if (params.building_types[o.type].store_capacity > 0) {
                ++camps;
                camp_store += cost_sum(o.store);
            }
        }
        // The closest their army is to an enemy vital building (pressure).
        std::int64_t pressure = -1;
        for (const auto& o : s.objects) {
            if (o.kind != realms::sim::ObjectKind::Building || o.owner == p || !params.building_types[o.type].vital) {
                continue;
            }
            for (const auto& e : s.entities) {
                const realms::sim::UnitType& u = params.unit_types[e.type];
                if (e.owner != p || u.worker || u.convoy_capacity > 0) {
                    continue;
                }
                const std::int64_t dx = std::abs(e.pos.x.floor_to_int() - (o.origin.x + o.size / 2));
                const std::int64_t dy = std::abs(e.pos.y.floor_to_int() - (o.origin.y + o.size / 2));
                const std::int64_t d = std::max(dx, dy);
                pressure = pressure < 0 ? d : std::min(pressure, d);
            }
        }
        const auto& st = world.player_state(p).stock;
        const char who = p == 0 ? a_or_b0 : (a_or_b0 == 'A' ? 'B' : 'A');
        std::printf("  %lld:%02lld %c: villagers %lld, army %lld (hungry %lld, no ammunition %lld), baggage %lld, "
                    "camps %lld (%lld), buildings %lld, store %d/%d/%d/%d/%d, %lld from the enemy centre\n",
                    static_cast<long long>(t / realms::sim::kTicksPerSecond / kSecondsPerMinute),
                    static_cast<long long>(t / realms::sim::kTicksPerSecond % kSecondsPerMinute), who,
                    static_cast<long long>(villagers), static_cast<long long>(army), static_cast<long long>(hungry),
                    static_cast<long long>(no_ammo), static_cast<long long>(carriers), static_cast<long long>(camps),
                    static_cast<long long>(camp_store), static_cast<long long>(buildings), st[0], st[1], st[2], st[3],
                    st[4], static_cast<long long>(pressure));
    }
}

}  // namespace

int main(int argc, char** argv) {
    std::string data_dir;
    std::string name_a;
    std::string name_b;
    std::int64_t games = 20;
    std::int64_t ticks = 36'000;  // 30 minutes
    std::int64_t min_win = -1;
    bool symmetric = false;
    std::int64_t min_both = -1;
    std::int64_t trace_seconds = 0;
    // --symmetric takes no value; the rest go in pairs.
    std::vector<std::string_view> args;
    for (int i = 1; i < argc; ++i) {
        if (std::string_view(argv[i]) == "--symmetric") {
            symmetric = true;
        } else {
            args.emplace_back(argv[i]);
        }
    }
    if (args.size() % 2 != 0) {
        return usage();
    }
    for (std::size_t i = 0; i + 1 < args.size(); i += 2) {
        const std::string_view key = args[i];
        const std::string_view value = args[i + 1];
        bool ok = true;
        if (key == "--data") {
            data_dir = value;
        } else if (key == "--a") {
            name_a = value;
        } else if (key == "--b") {
            name_b = value;
        } else if (key == "--games") {
            ok = parse_arg(value, games) && games > 0;
        } else if (key == "--ticks") {
            ok = parse_arg(value, ticks) && ticks > 0;
        } else if (key == "--min-both-sides") {
            ok = parse_arg(value, min_both);
        } else if (key == "--min-win-percent") {
            ok = parse_arg(value, min_win) && min_win <= kPercent;
        } else if (key == "--trace") {
            ok = parse_arg(value, trace_seconds) && trace_seconds > 0;
        } else {
            ok = false;
        }
        if (!ok) {
            return usage();
        }
    }
    if (data_dir.empty() || name_a.empty() || name_b.empty()) {
        return usage();
    }
    const auto data = realms::game::load_game_data(std::filesystem::path(data_dir));
    if (!data) {
        std::fprintf(stderr, "%s\n", data.error().c_str());
        return 2;
    }
    const auto& names = data->engine.ai_profile_names;
    const auto find = [&](const std::string& n) -> std::optional<std::uint8_t> {
        for (std::size_t i = 0; i < names.size(); ++i) {
            if (names[i] == n) {
                return static_cast<std::uint8_t>(i);
            }
        }
        return std::nullopt;
    };
    const auto a = find(name_a);
    const auto b = find(name_b);
    if (!a || !b) {
        std::fprintf(stderr, "Unknown profile: '%s'\n", (!a ? name_a : name_b).c_str());
        return 2;
    }
    if (data->engine.world.setup.starts.size() != 2) {
        std::fprintf(stderr, "The tourney needs exactly two players in engine.toml\n");
        return 2;
    }

    std::int64_t wins_a = 0;
    std::int64_t wins_b = 0;
    std::int64_t draws = 0;
    std::int64_t decisive = 0;  // wins by defeating the rival (not on points)
    std::int64_t routed_wins = 0;  // wins in which the loser suffered routs
    // Per map: who won the match in which A was player 0 (+1 A, -1 B, 0 draw).
    std::int64_t both_a = 0;  // maps A wins from both sides
    std::int64_t both_b = 0;
    int first_of_pair = 0;
    for (std::int64_t g = 0; g < games; ++g) {
        realms::sim::WorldParams params = data->engine.world;
        const auto pair = static_cast<std::uint64_t>(g / 2);
        params.map.seed += pair;
        params.setup.seed += pair;
        const bool a_first = g % 2 == 0;
        if (symmetric) {
            const realms::sim::World generated(params);
            params.scenario =
                realms::game::mirrored_scenario(realms::game::scenario_from_world(generated, "mirror", 2), *data)
                    .params;
        }
        params.ai_players = {{0, a_first ? *a : *b}, {1, a_first ? *b : *a}};
        realms::sim::World world(params);
        std::int64_t t = 0;
        for (; t < ticks && !world.player_state(0).defeated && !world.player_state(1).defeated; ++t) {
            world.step();
            if (trace_seconds > 0 && (t + 1) % (trace_seconds * realms::sim::kTicksPerSecond) == 0) {
                trace(world, params, a_first ? 'A' : 'B', t + 1);
            }
        }
        const bool p0_lost = world.player_state(0).defeated;
        const bool p1_lost = world.player_state(1).defeated;
        const std::int64_t v0 = live_value(world, params, 0);
        const std::int64_t v1 = live_value(world, params, 1);
        // Winner: 0, 1 or -1 (draw).
        int winner = -1;
        const bool by_points = p0_lost == p1_lost;
        if (!by_points) {
            winner = p1_lost ? 0 : 1;
            ++decisive;
        } else if (v0 != v1) {
            winner = v0 > v1 ? 0 : 1;
        }
        const std::int64_t routs0 = world.morale().routs_of(0);
        const std::int64_t routs1 = world.morale().routs_of(1);
        if (winner >= 0 && (winner == 0 ? routs1 : routs0) > 0) {
            ++routed_wins;
        }
        const char* result = "draw";
        if (winner < 0) {
            ++draws;
        } else {
            const bool a_won = (winner == 0) == a_first;
            (a_won ? wins_a : wins_b) += 1;
            result = a_won ? "A wins" : "B wins";
        }
        const int outcome = winner < 0 ? 0 : (((winner == 0) == a_first) ? 1 : -1);
        if (a_first) {
            first_of_pair = outcome;
        } else if (outcome != 0 && outcome == first_of_pair) {
            (outcome > 0 ? both_a : both_b) += 1;
        }
        std::printf(
            "match %2lld (seed +%llu, A is player %d): %s %s at %lld:%02lld (value %lld against %lld; "
            "routs %lld against %lld)\n",
            static_cast<long long>(g), static_cast<unsigned long long>(pair), a_first ? 0 : 1, result,
            by_points ? "on points" : "by defeat",
            static_cast<long long>(t / realms::sim::kTicksPerSecond / kSecondsPerMinute),
            static_cast<long long>(t / realms::sim::kTicksPerSecond % kSecondsPerMinute),
            static_cast<long long>(a_first ? v0 : v1), static_cast<long long>(a_first ? v1 : v0),
            static_cast<long long>(a_first ? routs0 : routs1), static_cast<long long>(a_first ? routs1 : routs0));
        std::fflush(stdout);
    }
    const std::int64_t win_pct = wins_a * kPercent / games;
    std::printf("A = %s, B = %s: A wins %lld, B wins %lld, draws %lld of %lld (A: %lld %%); %lld by defeat; "
                "%lld with the loser routed\n",
                name_a.c_str(), name_b.c_str(), static_cast<long long>(wins_a), static_cast<long long>(wins_b),
                static_cast<long long>(draws), static_cast<long long>(games), static_cast<long long>(win_pct),
                static_cast<long long>(decisive), static_cast<long long>(routed_wins));
    std::printf("Maps won from both sides: A %lld, B %lld (the map decides the rest)\n",
                static_cast<long long>(both_a), static_cast<long long>(both_b));
    if (min_both >= 0 && (both_a < min_both || both_a < 2 * both_b)) {
        return 1;
    }
    return min_win >= 0 && win_pct < min_win ? 1 : 0;
}
