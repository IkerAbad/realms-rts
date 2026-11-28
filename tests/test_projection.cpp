#include <cmath>
#include <cstdint>
#include <set>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "render/projection.hpp"
#include "sim/rng.hpp"

using realms::render::Camera;
using realms::render::IsoProjection;
using realms::render::Vec2;
using realms::render::ViewParams;

namespace {

ViewParams view_64x32() {
    ViewParams v;
    v.tile_width_px = 64;
    v.tile_height_px = 32;
    return v;
}

constexpr std::int32_t kMap = 256;

// The same condition as for_each_visible_tile, evaluated tile by tile.
std::set<std::pair<int, int>> brute_force_visible(const IsoProjection& p, const Camera& cam, Vec2 screen) {
    std::set<std::pair<int, int>> out;
    for (int j = 0; j < kMap; ++j) {
        for (int i = 0; i < kMap; ++i) {
            const Vec2 top = p.tile_top(i, j);
            const float left = top.x - p.half_width();
            const float right = top.x + p.half_width();
            const float bottom = top.y + 2.0f * p.half_height();
            if (right > cam.origin.x && left < cam.origin.x + screen.x && bottom > cam.origin.y &&
                top.y < cam.origin.y + screen.y) {
                out.insert({i, j});
            }
        }
    }
    return out;
}

}  // namespace

TEST_CASE("Projection: tile corners at the expected pixels") {
    const IsoProjection p(view_64x32());
    CHECK(p.tile_top(0, 0).x == 0.0f);
    CHECK(p.tile_top(0, 0).y == 0.0f);
    CHECK(p.tile_top(1, 0).x == 32.0f);  // one step in x: right-down
    CHECK(p.tile_top(1, 0).y == 16.0f);
    CHECK(p.tile_top(0, 1).x == -32.0f);  // one step in y: left-down
    CHECK(p.tile_top(0, 1).y == 16.0f);
}

TEST_CASE("Projection: round trip over the 65 536 tiles") {
    const IsoProjection p(view_64x32());
    for (int j = 0; j < kMap; ++j) {
        for (int i = 0; i < kMap; ++i) {
            // The centre of the tile falls back on the same tile.
            const Vec2 center{static_cast<float>(i) + 0.5f, static_cast<float>(j) + 0.5f};
            const Vec2 back = p.world_to_tile(p.tile_to_world(center));
            REQUIRE(static_cast<int>(std::floor(back.x)) == i);
            REQUIRE(static_cast<int>(std::floor(back.y)) == j);
        }
    }
}

TEST_CASE("Clipping: it matches brute force in 200 random cameras") {
    const IsoProjection p(view_64x32());
    realms::sim::Xoshiro256pp rng(123);
    const Vec2 world_lo = p.world_min(kMap, kMap);
    const Vec2 world_hi = p.world_max(kMap, kMap);
    for (int trial = 0; trial < 200; ++trial) {
        // Windows from 320x240 to 2560x1440, at any point of the map and somewhat outside.
        const Vec2 screen{static_cast<float>(rng.next_in_range(320, 2560)),
                          static_cast<float>(rng.next_in_range(240, 1440))};
        Camera cam;
        cam.origin = {static_cast<float>(rng.next_in_range(static_cast<int>(world_lo.x) - 3000,
                                                           static_cast<int>(world_hi.x) + 1000)) +
                          0.25f,
                      static_cast<float>(rng.next_in_range(-1000, static_cast<int>(world_hi.y) + 1000)) + 0.75f};

        std::set<std::pair<int, int>> iterated;
        int last_row = -1;
        bool ordered = true;
        realms::render::for_each_visible_tile(p, cam, screen, kMap, kMap, [&](int i, int j) {
            iterated.insert({i, j});
            ordered = ordered && (i + j) >= last_row;
            last_row = i + j;
        });
        REQUIRE(iterated == brute_force_visible(p, cam, screen));
        REQUIRE(ordered);
    }
}

TEST_CASE("Clipping: at 1920x1080 about 2 200 tiles are visited, not the 65 536") {
    const IsoProjection p(view_64x32());
    const Vec2 screen{1920.0f, 1080.0f};
    Camera cam;
    cam.center_on(p.tile_to_world({128.0f, 128.0f}), screen);
    int count = 0;
    realms::render::for_each_visible_tile(p, cam, screen, kMap, kMap, [&](int, int) { ++count; });
    MESSAGE("visible tiles at 1920x1080: " << count);
    CHECK(count > 1'900);
    CHECK(count < 2'400);
}

TEST_CASE("Camera: the centre of the screen never leaves the map's box") {
    const IsoProjection p(view_64x32());
    const Vec2 screen{1600.0f, 900.0f};
    Camera cam;
    cam.origin = {-1.0e6f, 1.0e6f};
    cam.clamp_to_map(p, kMap, kMap, screen);
    const Vec2 center = cam.origin + screen * 0.5f;
    CHECK(static_cast<double>(center.x) == doctest::Approx(static_cast<double>(p.world_min(kMap, kMap).x)));
    CHECK(static_cast<double>(center.y) == doctest::Approx(static_cast<double>(p.world_max(kMap, kMap).y)));
}
