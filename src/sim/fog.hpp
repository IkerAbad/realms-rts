#pragma once

// State of a tile in the fog of war, as a player sees it. It is kept apart
// so the presentation can use it without depending on the rest of the simulation.

#include <cstdint>

namespace realms::sim {

enum class Fog : std::uint8_t { Unexplored = 0, Explored = 1, Visible = 2 };

}  // namespace realms::sim
