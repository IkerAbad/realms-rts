#pragma once

// Random order tests (G2). Random orders on a real match: many
// valid (own units, objects that exist, map tiles) and others
// deliberately malformed (other players' or non-existent units, tiles off the map,
// out-of-range types, players who do not exist). The simulation must reject what is
// not valid without breaking, without leaving its invariants and without ceasing to be deterministic.

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "game/config.hpp"
#include "sim/rng.hpp"
#include "sim/world.hpp"

namespace realms::game {

struct FuzzParams {
    std::int32_t orders_per_tick = 1;   // orders generated in each tick
    std::int32_t max_units = 20;        // units per order, at most
    std::int32_t garbage_percent = 20;  // % of fields filled with garbage
};

// Random orders for the world's current tick.
[[nodiscard]] std::vector<sim::Command> random_orders(const sim::World& world, sim::Xoshiro256pp& rng,
                                                      const FuzzParams& params);

// A match with random orders: two worlds side by side with the same orders (they must
// give the same hash), invariants every check_every ticks, and at the end the recorded
// replay must play the same. failure says the first thing that went wrong.
struct FuzzResult {
    std::optional<std::string> failure;
    std::uint64_t hash = 0;
    std::int64_t orders = 0;
};
[[nodiscard]] FuzzResult run_fuzz(const GameData& data, std::uint64_t seed, std::int32_t ticks,
                                  const FuzzParams& params, std::int32_t check_every);

// What must never happen (units off the map, health out of range, a negative
// store...). Returns the first violation, or nothing.
[[nodiscard]] std::optional<std::string> check_invariants(const sim::World& world);

}  // namespace realms::game
