#pragma once

// Deterministic fixed-point vector arithmetic. The square root is an integer one
// (isqrt): the same result bit for bit on any compiler and CPU.

#include <bit>
#include <cassert>
#include <cstdint>

#include "sim/fixed.hpp"

namespace realms::sim {

// Integer square root rounded down: the largest r with r*r <= n. Newton on integers with
// an initial estimate from the number of bits: converges in <= 6 iterations for 64 bits.
[[nodiscard]] constexpr std::uint64_t isqrt(std::uint64_t n) noexcept {
    if (n < 2) {
        return n;
    }
    // 2^ceil(bits/2) >= sqrt(n): a starting point above, Newton descends monotonically.
    std::uint64_t x = std::uint64_t{1} << ((static_cast<unsigned>(std::bit_width(n)) + 1) / 2);
    while (true) {
        const std::uint64_t y = (x + n / x) / 2;
        if (y >= x) {
            return x;
        }
        x = y;
    }
}

struct FVec2 {
    Fixed x;
    Fixed y;

    friend constexpr FVec2 operator+(FVec2 a, FVec2 b) noexcept { return {a.x + b.x, a.y + b.y}; }
    friend constexpr FVec2 operator-(FVec2 a, FVec2 b) noexcept { return {a.x - b.x, a.y - b.y}; }
    friend constexpr FVec2 operator*(FVec2 a, Fixed k) noexcept { return {a.x * k, a.y * k}; }
    friend constexpr FVec2 operator*(FVec2 a, std::int32_t k) noexcept { return {a.x * k, a.y * k}; }
    friend constexpr bool operator==(FVec2, FVec2) noexcept = default;
};

// Dot product and squared length in 32.32 (int64): they do not overflow 16.16.
[[nodiscard]] constexpr std::int64_t dot_wide(FVec2 a, FVec2 b) noexcept {
    return mul_wide(a.x, b.x) + mul_wide(a.y, b.y);
}

[[nodiscard]] constexpr std::int64_t length_sq_wide(FVec2 v) noexcept {
    return dot_wide(v, v);
}

// Length in 16.16: the sqrt of a 32.32 value gives the root directly in 16.16.
[[nodiscard]] constexpr Fixed length(FVec2 v) noexcept {
    const std::int64_t sq = length_sq_wide(v);
    assert(sq >= 0);
    return Fixed::from_raw(static_cast<std::int32_t>(isqrt(static_cast<std::uint64_t>(sq))));
}

// Rescales v to the requested length. A null vector stays null.
[[nodiscard]] constexpr FVec2 with_length(FVec2 v, Fixed target) noexcept {
    const Fixed len = length(v);
    if (len.raw() == 0) {
        return {};
    }
    return {Fixed::from_raw(static_cast<std::int32_t>(std::int64_t{v.x.raw()} * target.raw() / len.raw())),
            Fixed::from_raw(static_cast<std::int32_t>(std::int64_t{v.y.raw()} * target.raw() / len.raw()))};
}

// Limits the length of v to max_len without changing its direction.
[[nodiscard]] constexpr FVec2 clamp_length(FVec2 v, Fixed max_len) noexcept {
    const std::int64_t max_sq = mul_wide(max_len, max_len);
    return length_sq_wide(v) > max_sq ? with_length(v, max_len) : v;
}

}  // namespace realms::sim
