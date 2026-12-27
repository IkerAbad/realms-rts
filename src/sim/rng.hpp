#pragma once

// Deterministic generators of the simulation. Only unsigned 64-bit integers, with
// modulo 2^64 arithmetic defined by the standard: identical output on every platform.
//
// xoshiro256++ and splitmix64: algorithms by Blackman and Vigna (public domain),
// https://prng.di.unimi.it/ . splitmix64 is only used to expand a 64-bit seed
// to the 256 bits of state, which is what the authors recommend.

#include <array>
#include <bit>
#include <cassert>
#include <cstdint>

namespace realms::sim {

class SplitMix64 {
public:
    explicit constexpr SplitMix64(std::uint64_t seed) noexcept : state_(seed) {}

    constexpr std::uint64_t next() noexcept {
        std::uint64_t z = (state_ += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31);
    }

private:
    std::uint64_t state_;
};

class Xoshiro256pp {
public:
    using State = std::array<std::uint64_t, 4>;

    explicit constexpr Xoshiro256pp(std::uint64_t seed) noexcept {
        SplitMix64 sm(seed);
        for (auto& word : s_) {
            word = sm.next();
        }
    }

    // Explicit state, to restore matches and for the reference vectors.
    // The all-zero state is invalid: the generator would return zeros forever.
    [[nodiscard]] static constexpr Xoshiro256pp from_state(const State& state) noexcept {
        assert(state[0] != 0 || state[1] != 0 || state[2] != 0 || state[3] != 0);
        Xoshiro256pp rng(0);
        rng.s_ = state;
        return rng;
    }

    constexpr std::uint64_t next() noexcept {
        const std::uint64_t result = std::rotl(s_[0] + s_[3], 23) + s_[0];
        const std::uint64_t t = s_[1] << 17;
        s_[2] ^= s_[0];
        s_[3] ^= s_[1];
        s_[1] ^= s_[2];
        s_[0] ^= s_[3];
        s_[2] ^= t;
        s_[3] = std::rotl(s_[3], 45);
        return result;
    }

    // Uniform integer in [0, bound). Lemire's method with 32x32->64 multiplication:
    // unbiased and without 128-bit integers, which MSVC does not have.
    constexpr std::uint32_t next_below(std::uint32_t bound) noexcept {
        assert(bound > 0);
        // The high 32 bits are the best quality ones in xoshiro256++.
        std::uint64_t m = (next() >> 32) * std::uint64_t{bound};
        auto low = static_cast<std::uint32_t>(m);
        if (low < bound) {
            const std::uint32_t threshold = (0u - bound) % bound;
            while (low < threshold) {
                m = (next() >> 32) * std::uint64_t{bound};
                low = static_cast<std::uint32_t>(m);
            }
        }
        return static_cast<std::uint32_t>(m >> 32);
    }

    // Uniform integer in [lo, hi], both included. Requires hi - lo < 2^32 - 1.
    constexpr std::int32_t next_in_range(std::int32_t lo, std::int32_t hi) noexcept {
        assert(lo <= hi);
        const auto span = static_cast<std::uint32_t>(std::int64_t{hi} - lo + 1);
        return static_cast<std::int32_t>(std::int64_t{lo} + next_below(span));
    }

    [[nodiscard]] constexpr const State& state() const noexcept { return s_; }

private:
    State s_{};
};

}  // namespace realms::sim
