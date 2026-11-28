#pragma once

// Formations (B5): line, column and square. A formation only counts with at least
// min_members units in it within cohesion_radius (counting itself).
//   - Column: marches faster, but deployed it hits worse.
//   - Line: everyone has a clear shot: ranged units hurt more; it marches somewhat slower.
//   - Square: the pike hedgehog, "far too dense for the cavalry to penetrate"
//     (Wikipedia, "Schiltron"): it cancels the charge and cavalry does it less damage;
//     but it is slow and an easy target for archers, as at Falkirk (1298).
// When moving in formation, each unit goes to its place around the destination.
//
// Determinism: spatial grid ordered by counting sort; places assigned by entity
// order.

#include <cstdint>
#include <span>
#include <vector>

#include <entt/entity/registry.hpp>

#include "sim/fixed.hpp"
#include "sim/movement.hpp"
#include "sim/tick.hpp"
#include "sim/units.hpp"

namespace realms::sim {

class StateHasher;

enum class FormationKind : std::uint8_t { None, Line, Column, Square };

// SetStance with kind = kFormationBase + FormationKind changes the formation.
inline constexpr std::uint8_t kFormationBase = 32;

struct Formation {
    FormationKind kind = FormationKind::None;
    // Derived (set by FormationSystem every tick; not part of the hash):
    bool active = false;                  // there are enough in formation around
    std::int32_t speed_percent = 100;
    std::int32_t attack_percent = 100;    // ranged units in line, deployed in column
    std::int32_t cavalry_taken_percent = 100;
    std::int32_t ranged_taken_percent = 100;
    bool stops_charge = false;
};

// Effects of a formation (engine.toml [formation.*]).
struct FormationEffect {
    std::int32_t speed_percent = 100;
    std::int32_t melee_attack_percent = 100;
    std::int32_t ranged_attack_percent = 100;
    std::int32_t cavalry_taken_percent = 100;
    std::int32_t ranged_taken_percent = 100;
    bool stops_charge = false;
};

// data/config/engine.toml, section [formation].
struct FormationParams {
    bool enabled = false;
    std::int32_t min_members = 1;
    Fixed cohesion_radius;
    Fixed spacing;                 // spacing between places, in tiles
    ArmorClassId cavalry_class = 0;
    FormationEffect line;
    FormationEffect column;
    FormationEffect square;
};

class FormationSystem {
public:
    FormationSystem(std::int32_t width, std::int32_t height, const FormationParams& params,
                    std::vector<UnitType> units);

    // SetStance with a formation kind: adopts it. Move of units in formation: each
    // one, to its place. Returns the units it has already sent (the rest, as usual).
    std::vector<entt::entity> apply(entt::registry& registry, MovementSystem& movement, const Command& command,
                                    std::span<const entt::entity> units, std::uint32_t& next_order_id, Tick tick);
    void update(entt::registry& registry);

    [[nodiscard]] bool enabled() const noexcept { return params_.enabled; }
    [[nodiscard]] const FormationParams& params() const noexcept { return params_; }
    // Places of n units of formation kind around target, facing in the
    // direction dir (from where they come to where they go).
    [[nodiscard]] std::vector<TileCoord> slots(FormationKind kind, std::size_t n, TileCoord target,
                                               FVec2 dir) const;
    void hash_into(StateHasher& h, const entt::registry& registry) const;

private:
    [[nodiscard]] const FormationEffect& effect(FormationKind k) const noexcept;

    std::int32_t width_;
    std::int32_t height_;
    FormationParams params_;
    std::vector<UnitType> units_;
};

}  // namespace realms::sim
