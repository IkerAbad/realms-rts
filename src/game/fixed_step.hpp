#pragma once

// Fixed-step clock ("Fix Your Timestep" pattern). It decides how many simulation ticks
// to run in each frame from the real time elapsed, measured in
// whole nanoseconds. It does not know SDL: the caller passes it the time.

#include <cstdint>

namespace realms::game {

struct FixedStepConfig {
    std::int64_t tick_ns = 0;
    // Cap on ticks per frame. It avoids the spiral of death: if a frame
    // takes longer than the ticks it generates, the delay is discarded instead of piling up.
    std::int32_t max_ticks_per_frame = 0;
};

struct StepPlan {
    std::int32_t ticks = 0;          // ticks to run in this frame
    std::int64_t dropped_ticks = 0;  // ticks discarded by the cap
    double alpha = 0.0;              // fraction [0, 1) of the next tick, for interpolation
};

class FixedStepClock {
public:
    explicit FixedStepClock(const FixedStepConfig& config);

    StepPlan advance(std::int64_t elapsed_ns);

    [[nodiscard]] std::int64_t accumulated_ns() const noexcept { return accumulator_ns_; }

private:
    FixedStepConfig config_;
    std::int64_t accumulator_ns_ = 0;
};

}  // namespace realms::game
