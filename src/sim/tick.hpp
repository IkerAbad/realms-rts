#pragma once

#include <cstdint>

namespace realms::sim {

// Tick counter. At 20 Hz, 2^32 ticks are 6.8 years of play.
using Tick = std::uint32_t;

// Simulation frequency. It is an architectural constant (rule 3), not a
// design parameter: changing it invalidates every magnitude in ticks in data/
// and every recorded replay. That is why it lives here and not in TOML.
inline constexpr std::int32_t kTicksPerSecond = 20;

}  // namespace realms::sim
