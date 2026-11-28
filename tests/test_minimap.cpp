// Minimap: it respects the fog of the watching player.

#include <vector>

#include <doctest/doctest.h>

#include "game/minimap.hpp"

using realms::game::minimap_dots;
using realms::sim::Snapshot;
using realms::sim::SnapshotEntity;
using realms::sim::SnapshotObject;

namespace {

const std::vector<realms::render::Rgba> kPlayers{{0, 0, 255, 255}, {255, 0, 0, 255}};
const std::vector<realms::render::Rgba> kNodes{{0, 255, 0, 255}};

SnapshotEntity unit(realms::sim::PlayerId owner, std::uint8_t seen_by) {
    SnapshotEntity e;
    e.owner = owner;
    e.seen_by = seen_by;
    return e;
}

}  // namespace

TEST_CASE("Minimap: one's own always; of the enemy, only what is seen or remembered") {
    Snapshot s;
    s.entities = {unit(0, 0b01), unit(1, 0b10), unit(1, 0b11)};  // player 0 does not see the 2nd one
    SnapshotObject hidden;
    hidden.id = 7;
    hidden.kind = realms::sim::ObjectKind::Building;
    hidden.owner = 1;
    hidden.seen_by = 0b10;
    hidden.origin = {40, 40};
    s.objects = {hidden};
    CHECK(minimap_dots(s, realms::sim::PlayerId{0}, kPlayers, kNodes).size() == 2);   // their own and the enemy one seen
    CHECK(minimap_dots(s, std::nullopt, kPlayers, kNodes).size() == 4);  // replay: everything
    // Remembered: it appears even if not seen.
    realms::sim::RememberedBuilding m;
    m.entity = static_cast<entt::entity>(7);
    m.owner = 1;
    m.footprint = {{40, 40}, 2};
    s.memory = {{m}, {}};
    const auto dots = minimap_dots(s, realms::sim::PlayerId{0}, kPlayers, kNodes);
    CHECK(dots.size() == 3);
    CHECK(std::ranges::any_of(dots,
                              [](const auto& d) { return d.origin == realms::sim::TileCoord{40, 40} && d.size == 2; }));
}
