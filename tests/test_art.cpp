// Own art generated in code (F1): figures, buildings, resources, terrain, effects,
// atlas and depth-sorted scene.

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "game/config.hpp"
#include "render/art.hpp"
#include "render/atlas.hpp"
#include "render/scene.hpp"

using realms::render::Atlas;
using realms::render::Image;
using realms::render::Pose;
using realms::render::SpriteImages;

namespace {

const realms::game::GameData& game_data() {
    static const realms::game::GameData data = [] {
        auto d = realms::game::load_game_data(REALMS_DATA_DIR);
        REQUIRE_MESSAGE(d.has_value(), (d ? std::string() : d.error()));
        return std::move(*d);
    }();
    return data;
}

bool same_pixels(const Image& a, const Image& b) {
    return a.width == b.width && a.height == b.height && a.rgba == b.rgba;
}

bool anchor_inside(const Image& img) {
    return img.anchor.x >= 0.0f && img.anchor.y >= 0.0f && img.anchor.x <= static_cast<float>(img.width) &&
           img.anchor.y <= static_cast<float>(img.height) + 1.0f;
}

}  // namespace

TEST_CASE("Art: data/art.toml covers all the types of the catalogues") {
    const auto& d = game_data();
    CHECK(d.art.units.size() == d.units.types.size());
    CHECK(d.art.buildings.size() == d.buildings.types.size());
    CHECK(d.art.nodes.size() == d.nodes.types.size());
    CHECK(d.art.terrain.size() == d.terrain.types.size());
    // The sizes come from the catalogues, not from the art.
    for (std::size_t i = 0; i < d.buildings.types.size(); ++i) {
        CHECK(d.art.buildings[i].size_tiles == d.buildings.types[i].type.size);
    }
}

TEST_CASE("Art: a name that does not exist, a repeated one or a missing one are rejected") {
    const auto& d = game_data();
    const auto art = std::ranges::find(d.files, std::string("art.toml"), &realms::game::DataFile::path);
    REQUIRE(art != d.files.end());
    const realms::game::Catalogs catalogs{d.terrain, d.units, d.buildings, d.nodes};
    const auto replaced = [&](std::string_view from, std::string_view to) {
        std::string t = art->text;
        const auto at = t.find(from);
        REQUIRE(at != std::string::npos);
        t.replace(at, from.size(), to);
        return realms::game::parse_art_spec(t, catalogs);
    };
    REQUIRE(realms::game::parse_art_spec(art->text, catalogs).has_value());
    const auto unknown = replaced("name = \"villager\"", "name = \"dragon\"");
    REQUIRE_FALSE(unknown.has_value());
    CHECK(unknown.error().find("dragon") != std::string::npos);
    const auto repeated = replaced("name = \"levy\"", "name = \"villager\"");
    REQUIRE_FALSE(repeated.has_value());
    CHECK(repeated.error().find("repetido") != std::string::npos);
    const auto bad_value = replaced("figure = \"person\"", "figure = \"robot\"");
    REQUIRE_FALSE(bad_value.has_value());
    CHECK(bad_value.error().find("robot") != std::string::npos);
}

TEST_CASE("Art: each figure has its poses, with the player's cloth, and walking changes the drawing") {
    const auto& d = game_data();
    for (std::size_t u = 0; u < d.art.units.size(); ++u) {
        CAPTURE(d.units.types[u].name);
        const SpriteImages idle = realms::render::paint_unit(d.art.units[u], d.art.style, Pose::Idle);
        REQUIRE_FALSE(idle.body.empty());
        CHECK(idle.body.opaque_pixels() > 40);
        CHECK(anchor_inside(idle.body));
        // Every figure carries something of its player's colour.
        CHECK_FALSE(idle.team.empty());
        // The player layer is in greys: it is tinted when drawn.
        bool gray = true;
        for (std::size_t i = 0; i + 3 < idle.team.rgba.size(); i += 4) {
            gray = gray && idle.team.rgba[i] == idle.team.rgba[i + 1] && idle.team.rgba[i + 1] == idle.team.rgba[i + 2];
        }
        CHECK(gray);
        const SpriteImages step = realms::render::paint_unit(d.art.units[u], d.art.style, Pose::StepA);
        const SpriteImages strike = realms::render::paint_unit(d.art.units[u], d.art.style, Pose::Strike);
        CHECK_FALSE(same_pixels(idle.body, step.body));
        // Whoever strikes (carries a weapon or is an engine) changes when striking; the pack mule and the
        // cart do not fight.
        const auto& art = d.art.units[u];
        const bool fights =
            art.figure == realms::render::Figure::Ram || art.figure == realms::render::Figure::Trebuchet ||
            ((art.figure == realms::render::Figure::Person || art.figure == realms::render::Figure::Rider) &&
             art.weapon != realms::render::Weapon::None && art.weapon != realms::render::Weapon::Satchel);
        if (fights) {
            CHECK_FALSE(same_pixels(idle.body, strike.body));
        }
    }
}

TEST_CASE("Art: the same art gives the same pixels (deterministic generation)") {
    const auto& d = game_data();
    const auto a = realms::render::paint_building(d.art.buildings[0], d.art.style, d.engine.view);
    const auto b = realms::render::paint_building(d.art.buildings[0], d.art.style, d.engine.view);
    CHECK(same_pixels(a.body, b.body));
    const auto t1 = realms::render::paint_terrain(d.art.terrain[0], d.engine.view, 1);
    const auto t2 = realms::render::paint_terrain(d.art.terrain[0], d.engine.view, 1);
    CHECK(same_pixels(t1, t2));
}

TEST_CASE("Art: buildings with height stick out above their footprint; fields and roads, at ground level") {
    const auto& d = game_data();
    const auto& view = d.engine.view;
    for (std::size_t b = 0; b < d.art.buildings.size(); ++b) {
        CAPTURE(d.buildings.types[b].name);
        const auto& art = d.art.buildings[b];
        const SpriteImages s = realms::render::paint_building(art, d.art.style, view);
        REQUIRE_FALSE(s.body.empty());
        CHECK(anchor_inside(s.body));
        const float above = s.body.anchor.y;  // from the anchor (centre of the footprint) upwards
        const float half_foot = static_cast<float>(view.tile_height_px * art.size_tiles) * 0.5f;
        const bool flat =
            art.shape == realms::render::BuildingShape::Field || art.shape == realms::render::BuildingShape::Road;
        const bool low =
            art.shape == realms::render::BuildingShape::Tents || art.shape == realms::render::BuildingShape::Stalls;
        if (flat) {
            CHECK(above <= half_foot + 2.0f);
        } else if (!low) {  // tents and stalls are low and do not fill the footprint
            // Above the back corner of the block, at least half a wall.
            CHECK(above > half_foot * static_cast<float>(art.inset_percent) / 100.0f + static_cast<float>(art.wall_px) * 0.5f);
        }
        // With a banner, a player layer; without a banner, canvas or awnings, none.
        const bool team = art.banner || art.shape == realms::render::BuildingShape::Stalls;
        CHECK(s.team.empty() == !team);
    }
}

TEST_CASE("Art: the terrain covers its whole diamond (no joins) and leaves the corners out") {
    const auto& d = game_data();
    const auto& view = d.engine.view;
    for (std::size_t t = 0; t < d.art.terrain.size(); ++t) {
        const Image img = realms::render::paint_terrain(d.art.terrain[t], view, 0);
        CHECK(img.width == view.tile_width_px);
        CHECK(img.height == view.tile_height_px);
        CHECK(img.at(view.tile_width_px / 2, view.tile_height_px / 2)[3] == 255);
        CHECK(img.at(view.tile_width_px / 2, 0)[3] == 255);  // top vertex
        CHECK(img.at(0, 0)[3] == 0);
        CHECK(img.at(view.tile_width_px - 1, view.tile_height_px - 1)[3] == 0);
    }
}

TEST_CASE("Art: trees vary and one in three is a pine") {
    const auto& d = game_data();
    const auto tree = std::ranges::find(d.art.nodes, realms::render::NodeShape::Tree, &realms::render::NodeArt::shape);
    REQUIRE(tree != d.art.nodes.end());
    REQUIRE(tree->variants >= 3);
    const Image a = realms::render::paint_node(*tree, d.art.style, d.engine.view, 0);
    const Image b = realms::render::paint_node(*tree, d.art.style, d.engine.view, 1);
    const Image pine = realms::render::paint_node(*tree, d.art.style, d.engine.view, 2);
    CHECK_FALSE(same_pixels(a, b));
    CHECK_FALSE(same_pixels(a, pine));
    // A pine is narrower than a leafy tree.
    CHECK(pine.width < a.width);
}

TEST_CASE("Atlas: all the art fits, without overlapping, and each sprite points to its pixels") {
    const auto& d = game_data();
    const Atlas atlas = realms::render::build_atlas(d.engine.view, d.art);
    CHECK(atlas.has_art());
    CHECK(atlas.width <= 2048);
    std::vector<realms::render::AtlasRegion> regions;
    for (const auto& poses : atlas.units) {
        for (const auto& p : poses) {
            REQUIRE(p.body.valid());
            regions.push_back(p.body.region);
            if (p.team.valid()) {
                regions.push_back(p.team.region);
            }
        }
    }
    for (const auto& b : atlas.buildings) {
        REQUIRE(b.body.valid());
        regions.push_back(b.body.region);
    }
    for (const auto& variants : atlas.nodes) {
        for (const auto& v : variants) {
            REQUIRE(v.valid());
            regions.push_back(v.region);
        }
    }
    for (const auto& f : atlas.flames) {
        REQUIRE(f.valid());
        regions.push_back(f.region);
    }
    REQUIRE(atlas.smoke.valid());
    REQUIRE(atlas.ground_ring.valid());
    for (std::size_t i = 0; i < regions.size(); ++i) {
        const auto& r = regions[i];
        CHECK(r.x_px + r.width_px <= atlas.width);
        CHECK(r.y_px + r.height_px <= atlas.height);
        for (std::size_t k = i + 1; k < regions.size(); ++k) {
            const auto& o = regions[k];
            const bool overlap = r.x_px < o.x_px + o.width_px && o.x_px < r.x_px + r.width_px &&
                                 r.y_px < o.y_px + o.height_px && o.y_px < r.y_px + r.height_px;
            CHECK_FALSE(overlap);
        }
    }
    // The atlas pixels are those of the painted image.
    const SpriteImages idle = realms::render::paint_unit(d.art.units[0], d.art.style, Pose::Idle);
    const auto& r = atlas.units[0][0].body.region;
    REQUIRE(r.width_px == idle.body.width);
    for (std::int32_t y = 0; y < r.height_px; y += 3) {
        for (std::int32_t x = 0; x < r.width_px; x += 3) {
            CHECK(atlas.texel(r.x_px + x, r.y_px + y) == idle.body.at(x, y));
        }
    }
    CHECK(atlas.flat_buildings.size() == d.art.buildings.size());
}

TEST_CASE("Scene with art: what is in front is painted later; mirror; half-built construction; fire and smoke") {
    const auto& d = game_data();
    const auto& view = d.engine.view;
    const Atlas atlas = realms::render::build_atlas(view, d.art);
    std::vector<std::array<std::uint8_t, 3>> colors;
    for (const auto& t : d.terrain.types) {
        colors.push_back(t.color);
    }
    realms::render::SceneBuilder builder(view, atlas, colors);
    const realms::render::IsoProjection proj(view);
    realms::render::Scene scene;
    scene.screen = {1280.0f, 720.0f};
    scene.camera.center_on(proj.tile_to_world({50.0f, 50.0f}), scene.screen);

    // A building and two figures: one behind (and smaller) and another in front.
    std::vector<realms::render::SceneObject> objects(1);
    objects[0].origin = {50, 50};
    objects[0].size = d.buildings.types[0].type.size;
    objects[0].art = realms::render::SceneObject::Art::Building;
    objects[0].art_type = 0;
    objects[0].team = {255, 0, 0, 255};
    const realms::render::Vec2 center =
        scene.camera.world_to_screen(proj.tile_to_world({50.0f + 1.5f, 50.0f + 1.5f}));
    std::vector<realms::render::Marker> markers(2);
    for (auto& m : markers) {
        m.unit_type = 0;
        m.owner = {0, 0, 255, 255};
    }
    markers[0].screen_pos = center + realms::render::Vec2{0.0f, 200.0f};   // in front
    markers[1].screen_pos = center + realms::render::Vec2{0.0f, -200.0f};  // behind
    markers[1].mirror = true;
    scene.objects = objects;
    scene.markers = markers;

    realms::render::SpriteBatch batch;
    builder.build(scene, batch);
    const auto& b_body = atlas.buildings[0].body.region;
    const auto& u_body = atlas.units[0][0].body.region;
    std::vector<std::size_t> building_at;
    std::vector<std::pair<std::size_t, float>> unit_at;  // index, y
    const auto inst = batch.instances();
    for (std::size_t i = 0; i < inst.size(); ++i) {
        if (inst[i].u0 == b_body.u0 && inst[i].v0 == b_body.v0) {
            building_at.push_back(i);
        }
        if (inst[i].u0 == u_body.u0 && inst[i].v0 == u_body.v0) {
            unit_at.emplace_back(i, inst[i].y);
            if (inst[i].y < center.y) {
                CHECK(inst[i].w < 0.0f);  // the one behind faces left: negative width
            }
        }
    }
    REQUIRE(building_at.size() == 1);
    REQUIRE(unit_at.size() == 2);
    for (const auto& [index, y] : unit_at) {
        if (y < center.y) {
            CHECK(index < building_at[0]);  // behind: before the building
        } else {
            CHECK(index > building_at[0]);  // in front: after
        }
    }

    // Under construction only the lower part shows; burning, flames and smoke.
    objects[0].build_permille = 0;
    objects[0].fire_permille = 1000;
    scene.objects = objects;
    scene.markers = {};
    batch.clear();
    builder.build(scene, batch);
    bool cropped = false;
    std::size_t flames = 0;
    std::size_t smoke = 0;
    for (const auto& i : batch.instances()) {
        if (i.u0 == b_body.u0 && i.v0 > b_body.v0) {
            cropped = true;
            CHECK(i.h < static_cast<float>(b_body.height_px));
        }
        for (const auto& f : atlas.flames) {
            flames += i.u0 == f.region.u0 && i.v0 == f.region.v0 ? 1 : 0;
        }
        smoke += i.u0 == atlas.smoke.region.u0 && i.v0 == atlas.smoke.region.v0 ? 1 : 0;
    }
    CHECK(cropped);
    const auto expected_flames =
        static_cast<std::size_t>(view.flames_per_tile * d.buildings.types[0].type.size);
    CHECK(flames == expected_flames);
    CHECK(smoke == expected_flames * 3);
}
