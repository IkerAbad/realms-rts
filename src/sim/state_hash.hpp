#pragma once

// Hash of the simulation state, 64-bit FNV-1a. Each value is broken down into
// bytes in explicit little-endian order, so the result does not depend on
// endianness or on structure padding. It is not cryptographic: it is used to
// detect divergences between replays, platforms and lockstep clients.

#include <cstdint>
#include <span>

#include "sim/fixed.hpp"

namespace realms::sim {

class StateHasher {
public:
    constexpr void add_u64(std::uint64_t v) noexcept {
        for (int i = 0; i < 8; ++i) {
            hash_ ^= (v >> (8 * i)) & 0xffU;
            hash_ *= kPrime;
        }
    }
    constexpr void add_u32(std::uint32_t v) noexcept { add_u64(v); }
    constexpr void add_i32(std::int32_t v) noexcept { add_u64(static_cast<std::uint32_t>(v)); }
    constexpr void add_fixed(Fixed v) noexcept { add_i32(v.raw()); }
    constexpr void add_bytes(std::span<const std::uint8_t> bytes) noexcept {
        add_u64(bytes.size());
        for (const std::uint8_t b : bytes) {
            hash_ ^= b;
            hash_ *= kPrime;
        }
    }

    [[nodiscard]] constexpr std::uint64_t value() const noexcept { return hash_; }

private:
    static constexpr std::uint64_t kOffsetBasis = 0xcbf29ce484222325ULL;
    static constexpr std::uint64_t kPrime = 0x100000001b3ULL;

    std::uint64_t hash_ = kOffsetBasis;
};

}  // namespace realms::sim
