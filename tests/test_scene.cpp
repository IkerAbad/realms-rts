#include <array>
#include <vector>

#include <doctest/doctest.h>

#include "render/atlas.hpp"
#include "render/scene.hpp"
#include "sim/map_gen.hpp"
#include "test_helpers.hpp"

using realms::render::Atlas;
using realms::render::AtlasRegion;
using realms::render::Camera;
using realms::render::Marker;
using realms::render::Scene;
using realms::render::SceneBuilder;
using realms::render::SpriteBatch;
using realms::render::Vec2;
using realms::render::ViewParams;

namespace {

ViewParams test_view() {
    ViewParams v;
    v.tile_width_px = 64;
    v.tile_height_px = 32;
    v.marker_radius_px = 5;
    v.elevation_shade_min_percent = 70;
    v.hillshade_step_percent = 0;
    v.debug_overlay_color = {0, 0, 255, 100};
    v.marker_selected_color = {0, 255, 0, 255};
    v.selection_rect_color = {0, 255, 0, 64};
    v.hover_tile_color = {255, 255, 255, 64};
    return v;
}

bool overlaps(const AtlasRegion& a, const AtlasRegion& b) {
    return a.x_px < b.x_px + b.width_px && b.x_px < a.x_px + a.width_px && a.y_px < b.y_px + b.height_px &&
           b.y_px < a.y_px + a.height_px;
}

const std::vector<std::array<std::uint8_t, 3>> kColors{{0, 0, 200}, {0, 200, 0}, {200, 200, 200}};

}  // namespace

TEST_CASE("Atlas: regions inside the atlas, without overlapping, with the expected shape") {
    const Atlas atlas = realms::render::build_atlas(test_view());
    CHECK(atlas.width == 128);  // smallest power of two for 64 + 2x12 + 4 + padding
    const std::array<AtlasRegion, 4> regions{atlas.tile_diamond, atlas.marker_disc, atlas.marker_ring, atlas.solid};
    for (std::size_t i = 0; i < regions.size(); ++i) {
        CHECK(regions[i].x_px + regions[i].width_px <= atlas.width);
        CHECK(regions[i].y_px + regions[i].height_px <= atlas.height);
        for (std::size_t k = i + 1; k < regions.size(); ++k) {
            CHECK_FALSE(overlaps(regions[i], regions[k]));
        }
    }
    const AtlasRegion& d = atlas.tile_diamond;
    // Centre of the diamond opaque and white; corners of the rectangle transparent.
    CHECK(atlas.texel(d.x_px + 32, d.y_px + 16)[3] == 255);
    CHECK(atlas.texel(d.x_px + 32, d.y_px + 16)[0] == 255);
    CHECK(atlas.texel(d.x_px, d.y_px)[3] == 0);
    CHECK(atlas.texel(d.x_px + 63, d.y_px + 31)[3] == 0);
    // The solid block is opaque over its whole usable region.
    const AtlasRegion& s = atlas.solid;
    CHECK(atlas.texel(s.x_px, s.y_px)[3] == 255);
    CHECK(atlas.texel(s.x_px + s.width_px - 1, s.y_px + s.height_px - 1)[3] == 255);
}

TEST_CASE("Scene: visible tiles + markers + rings + rectangle = instances") {
    const auto map_params = realms::test::test_map_params();
    const realms::sim::TileMap map = realms::sim::generate_map(map_params);
    const Atlas atlas = realms::render::build_atlas(test_view());
    SceneBuilder builder(test_view(), atlas, kColors);

    const std::vector<Marker> markers{
        {{100.0f, 100.0f}, false},
        {{200.0f, 150.0f}, true},
        {{-500.0f, 100.0f}, false},  // off screen: not drawn
    };
    Scene scene;
    scene.map = &map;
    scene.screen = {1280.0f, 720.0f};
    const realms::render::IsoProjection proj(test_view());
    scene.camera.center_on(proj.tile_to_world({128.0f, 128.0f}), scene.screen);
    scene.markers = markers;
    scene.drag_rect = realms::render::Rect{{10.0f, 10.0f}, {50.0f, 40.0f}};
    scene.hovered_tile = realms::sim::TileCoord{128, 128};

    SpriteBatch batch;
    const auto stats = builder.build(scene, batch);
    CHECK(stats.markers_drawn == 2);
    CHECK(stats.tiles_drawn > 800);
    // tiles + tile under the cursor + 2 discs + 1 ring + fill and 4 borders.
    CHECK(batch.size() == static_cast<std::size_t>(stats.tiles_drawn) + 1 + 2 + 1 + 5);
}

TEST_CASE("Scene: on the same terrain, the higher tile is lighter") {
    realms::sim::TileMap map(2, 1);
    map.set_terrain({0, 0}, 1);
    map.set_terrain({1, 0}, 1);
    map.set_elevation({0, 0}, 0);
    map.set_elevation({1, 0}, 7);
    const Atlas atlas = realms::render::build_atlas(test_view());
    SceneBuilder builder(test_view(), atlas, kColors);
    const auto low = builder.tile_color(map, {0, 0});
    const auto high = builder.tile_color(map, {1, 0});
    CHECK(high[1] == 200);             // maximum level: 100 % of the base colour
    CHECK(low[1] == 200 * 70 / 100);   // level 0: elevation_shade_min_percent
    // The cache is invalidated when the map changes.
    map.set_elevation({0, 0}, 7);
    CHECK(builder.tile_color(map, {0, 0})[1] == 200);
}

TEST_CASE("Scene: objects with base, body and highlight; owner ring and load dot") {
    const Atlas atlas = realms::render::build_atlas(test_view());
    SceneBuilder builder(test_view(), atlas, kColors);
    const realms::render::IsoProjection proj(test_view());
    std::vector<realms::render::SceneObject> objects(3);
    objects[0].origin = {128, 128};  // building: base + body + highlight
    objects[0].size = 3;
    objects[0].base = {0, 0, 255, 255};
    objects[0].body = {200, 200, 200, 255};
    objects[0].body_percent = 70;
    objects[0].highlighted = true;
    objects[1].origin = {130, 126};  // resource: body only
    objects[1].body = {0, 90, 0, 255};
    objects[2].origin = {10, 10};    // off screen
    objects[2].body = {0, 90, 0, 255};
    std::vector<Marker> markers(1);
    markers[0].screen_pos = {640.0f, 360.0f};
    markers[0].color = {1, 1, 1, 255};
    markers[0].owner = {255, 0, 0, 255};
    markers[0].badge = {0, 255, 0, 255};

    Scene scene;
    scene.screen = {1280.0f, 720.0f};
    scene.camera.center_on(proj.tile_to_world({128.0f, 128.0f}), scene.screen);
    scene.objects = objects;
    scene.markers = markers;
    SpriteBatch batch;
    const auto stats = builder.build(scene, batch);
    CHECK(stats.objects_drawn == 2);
    // 3 from the building + 1 from the resource + disc, owner ring and dot.
    REQUIRE(batch.size() == 3 + 1 + 3);
    const auto& base = batch.instances()[0];
    const auto& body = batch.instances()[1];
    CHECK(static_cast<double>(base.w) == doctest::Approx(3.0 * 64.0));
    CHECK(static_cast<double>(base.h) == doctest::Approx(3.0 * 32.0));
    CHECK(static_cast<double>(body.w) == doctest::Approx(0.7 * 3.0 * 64.0));
    // The body is centred on the footprint.
    CHECK(static_cast<double>(body.x + body.w * 0.5f) == doctest::Approx(static_cast<double>(base.x + base.w * 0.5f)));
    CHECK(batch.instances()[2].color == test_view().hover_tile_color);
}
