#pragma once

// The campaign season (H2). Wars of the past were fought in good weather: "In
// premodern times, campaigns were usually interrupted during the winter season", and in
// Europe the campaign ran "between the planting (late spring) and harvest times (late
// autumn)" (Wikipedia, "Military campaign"). Each season changes, as a percentage:
//   - farm_percent: the harvest rate on farms (0: there is nothing to harvest);
//   - forage_percent: what the forest gives to troops foraging (0: nothing);
//   - march_percent: marching speed (rain and mud);
//   - ration_percent: what the troops eat (125: 25 % more, because of the cold).
// The figures are design values (data/config/engine.toml, [[season.kind]]). Summer is the
// campaign season and is at 100 % in everything: with it, the game is the usual one.
//
// A game day lasts 18 minutes, so a match covers two or three days: by
// default the season does not change (season_ticks = 0) and the scenario or chapter sets it.
// With season_ticks > 0, it changes every so many ticks: spring, summer, autumn, winter.

#include <array>
#include <cstddef>
#include <cstdint>

#include "sim/tick.hpp"

namespace realms::sim {

inline constexpr std::size_t kSeasonCount = 4;  // spring, summer, autumn, winter, in that order
inline constexpr std::uint8_t kSummer = 1;

struct SeasonEffects {
    std::int32_t farm_percent = 100;
    std::int32_t forage_percent = 100;
    std::int32_t march_percent = 100;
    std::int32_t ration_percent = 100;
};

struct SeasonParams {
    std::array<SeasonEffects, kSeasonCount> seasons{};  // all at 100 %: no effect
    std::uint8_t start = kSummer;  // which season the match starts in
    Tick season_ticks = 0;         // 0: does not change
};

// Season at the given tick (index in seasons).
[[nodiscard]] inline std::uint8_t season_at(const SeasonParams& p, Tick tick) noexcept {
    const Tick passed = p.season_ticks > 0 ? tick / p.season_ticks : 0;
    return static_cast<std::uint8_t>((p.start + passed) % kSeasonCount);
}

[[nodiscard]] inline const SeasonEffects& season_effects(const SeasonParams& p, Tick tick) noexcept {
    return p.seasons[season_at(p, tick)];
}

}  // namespace realms::sim
