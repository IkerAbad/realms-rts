#pragma once

// RGBA8 texture atlas generated in code. It holds the basic shapes (diamond, disc,
// ring, solid block, in white to tint them) and, with an ArtSpec, all the own art
// (F1): figures in each pose with their player layer, buildings, resources, terrain
// textures, flames and smoke.

#include <array>
#include <cstdint>
#include <vector>

#include "render/art.hpp"
#include "render/view_params.hpp"

namespace realms::render {

// Rectangle of a sprite in the atlas, in UV coordinates normalised to 16 bits
// (0 = left/top edge, 65535 = right/bottom), as the shader reads them.
struct AtlasRegion {
    std::uint16_t u0 = 0;
    std::uint16_t v0 = 0;
    std::uint16_t u1 = 0;
    std::uint16_t v1 = 0;
    std::int32_t x_px = 0;  // origin in the atlas, in pixels
    std::int32_t y_px = 0;
    std::int32_t width_px = 0;
    std::int32_t height_px = 0;
};

// Sprite with its anchor: the pixel (from the top-left corner of the region) that
// is placed on the map point.
struct Sprite {
    AtlasRegion region;
    Vec2 anchor;

    [[nodiscard]] bool valid() const noexcept { return region.width_px > 0; }
};

// Body and player layer (team not valid if it has none).
struct SpritePair {
    Sprite body;
    Sprite team;
};

struct Atlas {
    std::int32_t width = 0;
    std::int32_t height = 0;
    std::vector<std::uint8_t> rgba;  // width * height * 4, fila a fila

    AtlasRegion tile_diamond;   // diamond of a tile, with a slightly dark edge
    AtlasRegion marker_disc;    // disco relleno
    AtlasRegion marker_ring;    // selection ring
    AtlasRegion solid;          // white block for coloured rectangles

    // Own art (empty without an ArtSpec).
    std::vector<std::vector<AtlasRegion>> terrain;           // by TerrainId: variants in greys
    std::vector<std::array<SpritePair, kPoseCount>> units;  // by UnitTypeId and pose
    std::vector<SpritePair> buildings;                       // by BuildingTypeId
    std::vector<std::vector<Sprite>> nodes;                  // by NodeTypeId: variants
    std::vector<Sprite> flames;                              // fotogramas
    Sprite smoke;
    Sprite ground_ring;
    Rgba smoke_color{};
    std::vector<std::uint8_t> flat_buildings;  // by BuildingTypeId: fields and roads (at ground level)

    [[nodiscard]] std::array<std::uint8_t, 4> texel(std::int32_t x, std::int32_t y) const noexcept;
    [[nodiscard]] bool has_art() const noexcept { return !units.empty() || !buildings.empty(); }
};

// Square size of the atlas: the smallest power of two that fits everything.
[[nodiscard]] Atlas build_atlas(const ViewParams& view, const ArtSpec& art = {});

}  // namespace realms::render
