#pragma once

// Scenario objectives (F4): what wins or loses a campaign match besides
// conquest. They are simulation rules (deterministic, in the hash); without objectives they
// do nothing and do not touch the hash, so normal matches do not change.
//
// A player wins when they have fulfilled all their objectives (keep objectives count
// while they do not fail; at least one of another kind is needed). They lose if a keep
// objective fails or if someone else wins first. The first to win decides the match.

#include <cstdint>
#include <optional>
#include <vector>

#include <entt/entity/fwd.hpp>

#include "sim/economy.hpp"
#include "sim/tick.hpp"
#include "sim/units.hpp"

namespace realms::sim {

class StateHasher;

enum class ObjectiveKind : std::uint8_t {
    Destroy,  // nothing of the type may remain (units or buildings of target, in the zone)
    Keep,     // something of the type must remain (of target); if nothing remains, it fails
    Survive,  // llegar al tick `ticks`
    Reach,    // have `count` own units of the type (or troops) in the zone
    Gather,   // have `count` of `resource` in the store
    Defeat,   // que target quede derrotado
    Have,     // have `count` units of the type (no type: troops) or finished buildings, in the zone if there is one
    Collect,  // have gathered `count` of `resource` since the start (what was delivered, even if spent)
};

enum class ObjectiveStatus : std::uint8_t { Pending, Done, Failed };

inline constexpr std::uint8_t kAnyObjectType = 0xFF;

struct Objective {
    ObjectiveKind kind = ObjectiveKind::Survive;
    PlayerId player = 0;  // whose objective it is
    PlayerId target = 0;  // owner of what is destroyed, kept or defeated
    bool units = false;   // Destroy, Keep, Reach, Have: `type` is a unit type (otherwise, a building type)
    std::uint8_t type = kAnyObjectType;  // kAnyObjectType: cualquiera (Reach: cualquier tropa)
    std::int32_t count = 1;              // Reach, Have: unidades o edificios; Gather: cantidad
    Resource resource = Resource::Food;  // Gather, Collect
    bool zoned = false;                  // with a zone; otherwise, the whole map
    TileCoord zone_min;                  // corners of the zone, included
    TileCoord zone_max;
    Tick ticks = 0;                      // Survive

    [[nodiscard]] bool in_zone(TileCoord c) const noexcept {
        return !zoned || (c.x >= zone_min.x && c.y >= zone_min.y && c.x <= zone_max.x && c.y <= zone_max.y);
    }
};

// data/config/engine.toml, section [objectives].
struct ObjectiveParams {
    std::int32_t check_every_ticks = 1;  // how often they are checked
};

class ObjectiveSystem {
public:
    ObjectiveSystem(const ObjectiveParams& params, std::vector<Objective> objectives, std::vector<UnitType> unit_types,
                    std::size_t player_count);

    // At the end of the tick (after combat). Does nothing without objectives or once decided.
    void update(const entt::registry& registry, const EconomySystem& economy, Tick tick);

    [[nodiscard]] bool active() const noexcept { return !objectives_.empty(); }
    [[nodiscard]] const std::vector<Objective>& objectives() const noexcept { return objectives_; }
    [[nodiscard]] const std::vector<ObjectiveStatus>& status() const noexcept { return status_; }
    [[nodiscard]] std::optional<PlayerId> winner() const noexcept { return winner_; }
    // A keep objective has failed, or someone else has won.
    [[nodiscard]] bool lost(PlayerId p) const noexcept;

    void hash_into(StateHasher& h) const;

private:
    [[nodiscard]] std::int32_t count_matching(const entt::registry& registry, const Objective& o, PlayerId owner) const;

    ObjectiveParams params_;
    std::vector<Objective> objectives_;
    std::vector<ObjectiveStatus> status_;
    std::vector<UnitType> unit_types_;
    std::size_t player_count_ = 0;
    std::optional<PlayerId> winner_;
};

}  // namespace realms::sim
