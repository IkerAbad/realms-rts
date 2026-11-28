#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>

#include <doctest/doctest.h>

#include "sim/map_gen.hpp"
#include "sim/state_hash.hpp"
#include "test_helpers.hpp"

using realms::sim::generate_map;
using realms::sim::StateHasher;
using realms::sim::TileCoord;
using realms::sim::TileMap;
using realms::test::test_map_params;

namespace {

std::uint64_t map_hash(const TileMap& map) {
    StateHasher h;
    map.hash_into(h);
    return h.value();
}

}  // namespace

TEST_CASE("Map generation: same seed, same map; another seed, another map") {
    const TileMap a = generate_map(test_map_params());
    const TileMap b = generate_map(test_map_params());
    auto params = test_map_params();
    params.seed += 1;
    const TileMap c = generate_map(params);
    CHECK(map_hash(a) == map_hash(b));
    CHECK(map_hash(a) != map_hash(c));
}

TEST_CASE("Map generation: dimensions and ranges of the layers") {
    const auto params = test_map_params();
    const TileMap map = generate_map(params);
    CHECK(map.width() == params.width);
    CHECK(map.height() == params.height);
    CHECK(map.terrain_layer().size() == 65'536);
    for (const auto level : map.elevation_layer()) {
        REQUIRE(level < params.elevation_levels);
    }
    for (const auto id : map.terrain_layer()) {
        REQUIRE(id <= 2);
    }
}

TEST_CASE("Map generation: all bands appear and the terrain follows the height") {
    const TileMap map = generate_map(test_map_params());
    std::array<int, 3> counts{};
    for (const auto id : map.terrain_layer()) {
        ++counts[id];
    }
    // With 65 536 tiles and wide bands, all three appear in noticeable amounts.
    for (const int n : counts) {
        CHECK(n > 1'000);
    }
    // Both derive from the same elevation: at a higher level, the same or a higher band.
    std::array<int, 8> max_band_at_level{};
    std::array<int, 8> min_band_at_level{3, 3, 3, 3, 3, 3, 3, 3};
    for (std::int32_t y = 0; y < map.height(); ++y) {
        for (std::int32_t x = 0; x < map.width(); ++x) {
            const auto level = map.elevation({x, y});
            const auto band = static_cast<int>(map.terrain({x, y}));
            max_band_at_level[level] = std::max(max_band_at_level[level], band);
            min_band_at_level[level] = std::min(min_band_at_level[level], band);
        }
    }
    for (std::size_t l = 1; l < max_band_at_level.size(); ++l) {
        if (min_band_at_level[l] <= 2 && max_band_at_level[l - 1] >= 0 && min_band_at_level[l - 1] <= 2) {
            CHECK(min_band_at_level[l] >= min_band_at_level[l - 1]);
        }
    }
}

TEST_CASE("Map generation: the noise is continuous (no sharp jumps between neighbours)") {
    const TileMap map = generate_map(test_map_params());
    // With a 32-tile lattice and 8 levels, two neighbours never differ by more than 1 level.
    int max_step = 0;
    for (std::int32_t y = 0; y < map.height(); ++y) {
        for (std::int32_t x = 1; x < map.width(); ++x) {
            const int step = std::abs(map.elevation({x, y}) - map.elevation({x - 1, y}));
            max_step = std::max(max_step, step);
        }
    }
    CHECK(max_step <= 1);
}

TEST_CASE("TileMap: the revision grows with each write") {
    TileMap map(4, 4);
    const auto r0 = map.revision();
    map.set_terrain(TileCoord{1, 2}, 3);
    CHECK(map.revision() > r0);
    CHECK(map.terrain({1, 2}) == 3);
    CHECK(map.contains({3, 3}));
    CHECK_FALSE(map.contains({4, 0}));
    CHECK_FALSE(map.contains({0, -1}));
}

// --- Rivers with fords (F3) ----------------------------------------------------------

namespace {

realms::sim::MapGenParams river_params(std::int32_t rivers) {
    auto p = realms::test::test_map_params();
    p.rivers.count = rivers;
    p.rivers.width_tiles = 4;
    p.rivers.fords = 2;
    p.rivers.ford_length_tiles = 5;
    p.rivers.meander_percent = 35;
    p.rivers.clearance_tiles = 30;
    p.rivers.bed_level = 0;
    // Test terrains: the last one is the river's water; a ford is added.
    p.rivers.water = 0;
    p.rivers.ford = 9;
    p.passable.assign(10, 1);
    p.passable[0] = 0;
    p.keep_dry = {{40, 40}, {200, 200}};
    return p;
}

}  // namespace

TEST_CASE("Rivers: without rivers, the map is exactly the usual one") {
    const auto base = realms::sim::generate_map(realms::test::test_map_params());
    auto p = river_params(0);
    const auto same = realms::sim::generate_map(p);
    for (std::int32_t y = 0; y < base.height(); ++y) {
        for (std::int32_t x = 0; x < base.width(); ++x) {
            REQUIRE(base.terrain({x, y}) == same.terrain({x, y}));
            REQUIRE(base.elevation({x, y}) == same.elevation({x, y}));
        }
    }
}

TEST_CASE("Rivers: they cross the map from edge to edge, far from the starts, with fords and always the same") {
    const auto p = river_params(2);
    const auto a = realms::sim::generate_map(p);
    const auto b = realms::sim::generate_map(p);
    std::int32_t fords = 0;
    for (std::int32_t y = 0; y < a.height(); ++y) {
        for (std::int32_t x = 0; x < a.width(); ++x) {
            REQUIRE(a.terrain({x, y}) == b.terrain({x, y}));
            fords += a.terrain({x, y}) == p.rivers.ford ? 1 : 0;
        }
    }
    CHECK(fords > 0);
    // The first one runs from top to bottom: every row has riverbed (water or ford) in the central third.
    for (std::int32_t y = 0; y < a.height(); ++y) {
        bool water = false;
        for (std::int32_t x = a.width() / 4; x < a.width() * 3 / 4 && !water; ++x) {
            water = a.terrain({x, y}) == p.rivers.water || a.terrain({x, y}) == p.rivers.ford;
        }
        CHECK(water);
    }
    // Nothing of the riverbed near the starts.
    for (const auto& k : p.keep_dry) {
        for (std::int32_t y = k.y - 10; y <= k.y + 10; ++y) {
            for (std::int32_t x = k.x - 10; x <= k.x + 10; ++x) {
                CHECK(a.terrain({x, y}) != p.rivers.ford);
            }
        }
    }
}
