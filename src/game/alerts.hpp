#pragma once

// Alerts to the player: they compare the previous state with the current one and say what deserves
// their attention (they are being attacked, something is burning, their troops are going hungry, there is no food left for
// rations, a new unit is ready). Each kind of alert has a minimum wait
// per zone so as not to flood the screen. It is presentation: it does not touch the simulation.

#include <cstdint>
#include <string>
#include <vector>

#include "game/config.hpp"
#include "sim/world.hpp"

namespace realms::game {

enum class AlertKind : std::uint8_t { UnderAttack, Fire, Hunger, NoFood, UnitReady, Rout, Sickness, Count };

struct Alert {
    AlertKind kind = AlertKind::UnderAttack;
    sim::TileCoord where;  // to move the camera
    sim::Tick tick = 0;
};

class AlertTracker {
public:
    explicit AlertTracker(const AlertParams& params) : params_(params) {}

    // New alerts for player me between prev and curr (consecutive ticks or not).
    std::vector<Alert> update(const sim::Snapshot& prev, const sim::Snapshot& curr, sim::PlayerId me);

    // The alerts still on screen at the given tick, the most recent first.
    [[nodiscard]] std::vector<Alert> shown(sim::Tick now) const;

private:
    bool allow(AlertKind kind, sim::TileCoord where, sim::Tick tick);

    struct Last {
        AlertKind kind;
        sim::TileCoord zone;
        sim::Tick tick;
    };
    AlertParams params_;
    std::vector<Last> last_;
    std::vector<Alert> recent_;
};

}  // namespace realms::game
