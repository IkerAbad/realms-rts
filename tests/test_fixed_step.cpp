#include <doctest/doctest.h>

#include "game/fixed_step.hpp"

using realms::game::FixedStepClock;
using realms::game::FixedStepConfig;

namespace {
constexpr std::int64_t kMs = 1'000'000;
constexpr FixedStepConfig kConfig{50 * kMs, 5};
}  // namespace

TEST_CASE("Fixed step: 200 ms of real time are exactly 4 ticks") {
    SUBCASE("in a single frame") {
        FixedStepClock clock(kConfig);
        const auto plan = clock.advance(200 * kMs);
        CHECK(plan.ticks == 4);
        CHECK(plan.dropped_ticks == 0);
        CHECK(clock.accumulated_ns() == 0);
    }
    SUBCASE("in frames of 16 ms (60 Hz)") {
        FixedStepClock clock(kConfig);
        std::int32_t ticks = 0;
        std::int64_t elapsed = 0;
        while (elapsed + 16 * kMs <= 200 * kMs) {
            ticks += clock.advance(16 * kMs).ticks;
            elapsed += 16 * kMs;
        }
        ticks += clock.advance(200 * kMs - elapsed).ticks;  // remainder: 8 ms
        CHECK(ticks == 4);
        CHECK(clock.accumulated_ns() == 0);
    }
}

TEST_CASE("Fixed step: the partial remainder is kept between frames") {
    FixedStepClock clock(kConfig);
    CHECK(clock.advance(49 * kMs).ticks == 0);
    CHECK(clock.advance(1 * kMs).ticks == 1);
    CHECK(clock.accumulated_ns() == 0);
}

TEST_CASE("Fixed step: alpha is the fraction of the next tick") {
    FixedStepClock clock(kConfig);
    const auto plan = clock.advance(75 * kMs);
    CHECK(plan.ticks == 1);
    CHECK(plan.alpha == doctest::Approx(0.5));
}

TEST_CASE("Fixed step: a long stall does not cause the spiral of death") {
    FixedStepClock clock(kConfig);
    const auto plan = clock.advance(1'010 * kMs);  // 20 ticks debidos + 10 ms
    CHECK(plan.ticks == 5);
    CHECK(plan.dropped_ticks == 15);
    CHECK(clock.accumulated_ns() == 10 * kMs);
    CHECK(clock.advance(0).ticks == 0);
}

TEST_CASE("Fixed step: a clock that goes backwards does not subtract time") {
    FixedStepClock clock(kConfig);
    CHECK(clock.advance(30 * kMs).ticks == 0);
    CHECK(clock.advance(-100 * kMs).ticks == 0);
    CHECK(clock.accumulated_ns() == 30 * kMs);
}
