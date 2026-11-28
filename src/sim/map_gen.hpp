#pragma once

// Deterministic map generation: value noise in two octaves, all in integers.
// The same seed and the same parameters give the same map on any platform.

#include <cstdint>
#include <vector>

#include "sim/tile_map.hpp"

namespace realms::sim {

// Normalised elevation of the generator: [0, kElevationRange).
inline constexpr std::int32_t kElevationRange = 65536;

// Tiles with elevation < max_elevation (and >= the previous band) get this terrain.
struct TerrainBand {
    std::int32_t max_elevation = 0;
    TerrainId terrain = 0;
};

// Rivers (F3): from one edge to the opposite one, meandering, far from the keep_dry points and with
// fords (shallow water that can be crossed) spread along them. With count = 0 nothing
// is touched (not even the random generator): the map is the usual one.
struct RiverParams {
    std::int32_t count = 0;
    std::int32_t width_tiles = 0;
    std::int32_t fords = 0;             // fords per river
    std::int32_t ford_length_tiles = 0; // length of each ford along the riverbed
    std::int32_t meander_percent = 0;   // probability of straying one tile at each step
    std::int32_t clearance_tiles = 0;   // minimum distance to each keep_dry point
    std::int32_t bed_level = 0;         // height level of the riverbed
    TerrainId water = 0;
    TerrainId ford = 0;
    // Banks of each ford: the land within landing_tiles becomes this terrain (no
    // forest), so trees do not block the way.
    TerrainId landing = 0;
    std::int32_t landing_tiles = 0;
};

struct MapGenParams {
    std::uint64_t seed = 0;
    std::int32_t width = 0;
    std::int32_t height = 0;
    // Distance between points of the lattice of the first octave, in tiles.
    // The second octave uses half.
    std::int32_t noise_cell_tiles = 0;
    // Number of height levels: elevation is quantised to [0, elevation_levels).
    std::int32_t elevation_levels = 0;
    // Sorted by increasing max_elevation; the last must reach kElevationRange.
    std::vector<TerrainBand> bands;
    RiverParams rivers;
    std::vector<TileCoord> keep_dry;  // player starts: rivers do not pass near them
    std::vector<std::uint8_t> passable;  // by TerrainId: to put the fords where they help
};

[[nodiscard]] TileMap generate_map(const MapGenParams& params);

}  // namespace realms::sim
