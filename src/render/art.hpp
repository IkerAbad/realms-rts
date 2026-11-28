#pragma once

// Own art generated in code (F1). Nothing is loaded from outside: every figure, building,
// tree, terrain texture, flame or puff of smoke is painted at start-up with
// smoothed primitives (circles, capsules, polygons) from data/art.toml.
//
// Each sprite has two layers: the body, with its colours, and the player layer, in
// greys (the shading), which is tinted with the owner's colour when drawn: tunics,
// caparisons, banners. Whatever covers the cloth (an arm, a shield) erases it from the
// player layer, so drawing one on top of the other gives the right figure.

#include <array>
#include <cstdint>
#include <vector>

#include "render/projection.hpp"
#include "render/view_params.hpp"

namespace realms::render {

using Rgb = std::array<std::uint8_t, 3>;

enum class Figure : std::uint8_t { Person, Rider, PackAnimal, Cart, Ram, Trebuchet };
enum class Weapon : std::uint8_t { None, Spear, Lance, Sword, Axe, Bow, Crossbow, Hammer, Pick, Satchel };
enum class Helmet : std::uint8_t { None, Hood, Kettle, Great };
enum class Armor : std::uint8_t { None, Mail, Plate };

struct UnitArt {
    Figure figure = Figure::Person;
    Weapon weapon = Weapon::None;
    Helmet helmet = Helmet::None;
    Armor armor = Armor::None;
    bool shield = false;
    bool robe = false;           // tunic down to the feet
    std::int32_t height_px = 0;  // height of a standing person
    Rgb skin{};
    Rgb cloth{};    // colour of the cloth if there is no owner (the player layer covers it)
    Rgb garment{};  // clothes that are not the player's: hose, hood, apron
    Rgb metal{};
    Rgb wood{};
    Rgb beast{};    // caballo, mula, buey
};

enum class BuildingShape : std::uint8_t { Block, Field, Road, Wall, Tower, Tents, Stalls, Mill };
enum class Roof : std::uint8_t { None, Gable, Hip, Flat, Battlements, Stakes, Cone };
enum class Surface : std::uint8_t { Stone, Wood, Plaster, Thatch, Tile, Canvas, Soil };

struct BuildingArt {
    std::int32_t size_tiles = 1;  // de buildings.toml
    BuildingShape shape = BuildingShape::Block;
    Roof roof = Roof::Gable;
    Surface wall_surface = Surface::Plaster;
    Surface roof_surface = Surface::Thatch;
    Rgb wall{};
    Rgb roof_color{};
    Rgb trim{};  // vigas, postes, marcos
    std::int32_t wall_px = 0;
    std::int32_t roof_px = 0;
    std::int32_t inset_percent = 100;  // side of the block relative to the footprint
    std::int32_t windows = 0;          // per face
    bool door = false;
    bool gate = false;     // arch open on both faces (wall gates)
    bool timber = false;   // timber framing over the plaster
    bool chimney = false;
    bool banner = false;   // player's banner
};

enum class NodeShape : std::uint8_t { Tree, Pine, Bush, Rocks, Ore, Rubble };

struct NodeArt {
    std::int32_t size_tiles = 1;  // de resources.toml
    NodeShape shape = NodeShape::Tree;
    Rgb main{};
    Rgb accent{};  // bayas, vetas, tablones
    std::int32_t height_px = 0;
    std::int32_t variants = 1;
};

enum class TerrainTexture : std::uint8_t { Grass, Water, Sand, Rock, Soil };

struct TerrainArt {
    TerrainTexture texture = TerrainTexture::Grass;
    std::int32_t grain_percent = 0;  // amplitude of the grain (noise) over the terrain colour
};

struct EffectArt {
    Rgb flame_outer{};
    Rgb flame_inner{};
    Rgb smoke{};
    std::int32_t flame_px = 0;  // height of a flame
    std::int32_t smoke_px = 0;  // diameter of a puff
};

// Light and outlines, common to everything.
struct ArtStyle {
    std::int32_t light_left_percent = 100;   // brightness of the faces facing left
    std::int32_t light_right_percent = 100;  // and right (the light comes from the top left)
    Rgb outline{};
    std::int32_t outline_alpha_percent = 0;
    std::int32_t shadow_alpha_percent = 0;
    std::int32_t grain_percent = 0;  // noise of the materials
};

struct ArtSpec {
    ArtStyle style;
    std::vector<UnitArt> units;          // by UnitTypeId
    std::vector<BuildingArt> buildings;  // by BuildingTypeId
    std::vector<NodeArt> nodes;          // by NodeTypeId
    std::vector<TerrainArt> terrain;     // by TerrainId
    std::int32_t terrain_variants = 1;
    EffectArt effects;
    std::int32_t flame_frames = 1;
};

// RGBA8 image with straight alpha. anchor: the point placed on the map (the feet of
// a figure, the centre of the footprint of a building or a resource).
struct Image {
    std::int32_t width = 0;
    std::int32_t height = 0;
    std::vector<std::uint8_t> rgba;
    Vec2 anchor;

    [[nodiscard]] bool empty() const noexcept { return width == 0 || height == 0; }
    [[nodiscard]] std::array<std::uint8_t, 4> at(std::int32_t x, std::int32_t y) const noexcept;
    // Pixels with some alpha.
    [[nodiscard]] std::int32_t opaque_pixels() const noexcept;
};

// Body and player layer (empty if it has none).
struct SpriteImages {
    Image body;
    Image team;
};

// Poses of a figure, all facing right (facing left is drawn mirrored).
enum class Pose : std::uint8_t { Idle, StepA, StepB, Act, Strike, Count };
inline constexpr std::size_t kPoseCount = static_cast<std::size_t>(Pose::Count);

[[nodiscard]] SpriteImages paint_unit(const UnitArt& art, const ArtStyle& style, Pose pose);
[[nodiscard]] SpriteImages paint_building(const BuildingArt& art, const ArtStyle& style, const ViewParams& view);
[[nodiscard]] Image paint_node(const NodeArt& art, const ArtStyle& style, const ViewParams& view, std::int32_t variant);
// In greys: it is tinted with the terrain colour (which already has the height shading).
[[nodiscard]] Image paint_terrain(const TerrainArt& art, const ViewParams& view, std::int32_t variant);
[[nodiscard]] Image paint_flame(const EffectArt& art, std::int32_t frame, std::int32_t frames);
// In greys with alpha decreasing towards the edge: it is tinted when drawn.
[[nodiscard]] Image paint_smoke(const EffectArt& art);
// Hollow 2:1 ellipse at the feet of a selected unit, in white.
[[nodiscard]] Image paint_ground_ring(std::int32_t width_px);

}  // namespace realms::render
