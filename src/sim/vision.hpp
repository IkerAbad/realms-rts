#pragma once

// Fog of war. Only what someone has seen is known. For each player and tile:
//   unexplored -> explored (seen at some time) -> visible now.
// Sight comes from their units and buildings (sight_tiles), and it is realistic:
//   - trees (nodes that block sight) let you see cover_depth_tiles tiles of
//     forest; beyond that, nothing. A unit among trees is only seen from close by
//     (spot_in_cover_tiles); a building, because of its size, as soon as one tile
//     of its footprint is seen. Felling opens up the view;
//   - height: from above one sees further downhill (elevation_sight_per_level
//     tiles per level of difference) and a hill higher than both ends hides what
//     lies behind;
//   - daylight: at night sight falls to night_sight_percent, with gradual dawn and
//     dusk.
// Of enemy buildings the last state seen is remembered: if they fall without anyone
// seeing it, they still show until someone looks again.
//
// The simulation computes it (the AI uses it, so it is part of the hash) every
// interval_ticks. Disabled (enabled = false), everything is visible: it is the world of the
// movement, combat and economy tests.

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <entt/entity/registry.hpp>

#include "sim/economy.hpp"
#include "sim/fog.hpp"
#include "sim/tick.hpp"
#include "sim/tile_map.hpp"
#include "sim/units.hpp"

namespace realms::sim {

class StateHasher;

// data/config/engine.toml, section [vision].
struct VisionParams {
    bool enabled = false;
    std::int32_t interval_ticks = 1;
    std::int32_t elevation_sight_per_level = 0;
    std::int32_t cover_depth_tiles = 0;
    std::int32_t spot_in_cover_tiles = 0;
    // Day: day_ticks of light (the first and last twilight_ticks, dawn and
    // dusk) and night_ticks of night; the match starts at tick start_tick of the cycle.
    std::int32_t day_ticks = 1;
    std::int32_t night_ticks = 0;
    std::int32_t twilight_ticks = 0;
    std::int32_t night_sight_percent = 100;
    std::int32_t start_tick = 0;
};

// Enemy building as it was last seen.
struct RememberedBuilding {
    entt::entity entity = entt::null;
    BuildingTypeId type = 0;
    PlayerId owner = 0;
    Footprint footprint;
    std::int32_t hp = 0;
    bool complete = false;
    bool burned = false;
    bool burning = false;
};

class VisionSystem {
public:
    VisionSystem(const VisionParams& params, const TileMap& map, std::vector<UnitType> units,
                 std::vector<BuildingType> buildings, std::vector<ResourceNodeType> nodes, std::int32_t players);

    // Recomputes visibility when due (every interval_ticks) or when asked (force).
    void update(const entt::registry& registry, Tick tick, bool force = false);

    [[nodiscard]] bool enabled() const noexcept { return params_.enabled; }
    // % of daytime sight in this tick (100 by day, night_sight_percent at night).
    [[nodiscard]] std::int32_t daylight_percent(Tick tick) const noexcept;
    [[nodiscard]] bool visible(PlayerId p, TileCoord c) const noexcept;
    [[nodiscard]] bool explored(PlayerId p, TileCoord c) const noexcept;
    // Does player p see this unit or this building? (their own, always)
    [[nodiscard]] bool sees_unit(const entt::registry& registry, PlayerId p, entt::entity e) const;
    [[nodiscard]] bool sees_footprint(PlayerId p, const Footprint& f) const noexcept;
    [[nodiscard]] std::span<const RememberedBuilding> memory(PlayerId p) const noexcept;
    // Layer for the presentation (Fog per tile); null if disabled.
    [[nodiscard]] std::shared_ptr<const std::vector<std::uint8_t>> fog_layer(PlayerId p) const;
    void hash_into(StateHasher& h) const;

private:
    static constexpr std::uint8_t kVisible = 1;
    static constexpr std::uint8_t kNear = 2;
    static constexpr std::uint8_t kExplored = 4;

    struct Observer {
        TileCoord tile;
        std::int32_t sight;
        bool operator==(const Observer&) const = default;
    };

    [[nodiscard]] std::size_t index(TileCoord c) const noexcept {
        return static_cast<std::size_t>(c.y) * static_cast<std::size_t>(width_) + static_cast<std::size_t>(c.x);
    }
    [[nodiscard]] bool line_clear(TileCoord from, TileCoord to, std::int32_t h_from, std::int32_t h_to) const noexcept;
    void look(std::vector<std::uint8_t>& flags, const Observer& o, std::int32_t daylight) const;
    void remember(const entt::registry& registry, PlayerId p);

    VisionParams params_;
    const TileMap& map_;
    std::int32_t width_;
    std::int32_t height_;
    std::vector<UnitType> units_;
    std::vector<BuildingType> buildings_;
    std::vector<ResourceNodeType> nodes_;
    std::vector<std::uint8_t> cover_;               // tile with trees that block sight
    std::vector<std::vector<std::uint8_t>> flags_;  // per player and tile: kVisible | kNear | kExplored
    std::vector<std::vector<RememberedBuilding>> memory_;
    std::vector<std::shared_ptr<const std::vector<std::uint8_t>>> fog_;
    std::vector<Observer> observers_;
    std::uint64_t digest_ = 0;  // summary of the state, rebuilt at each computation
};

}  // namespace realms::sim
