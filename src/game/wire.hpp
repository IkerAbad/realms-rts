#pragma once

// Binary encoding shared by replays (M5) and the network (E1): integers in
// explicit little-endian, without depending on the machine's byte order.
// An order: u32 tick, u8 player, u8 type, u32 n + n x u32 units, i32 x, i32 y,
// u32 object, u8 kind. A str: u32 length + bytes.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "sim/units.hpp"

namespace realms::game {

class ByteWriter {
public:
    void u8(std::uint8_t v) { out_.push_back(v); }
    void u32(std::uint32_t v) { le(v, sizeof(std::uint32_t)); }
    void i32(std::int32_t v) { u32(static_cast<std::uint32_t>(v)); }
    void u64(std::uint64_t v) { le(v, sizeof(std::uint64_t)); }
    void count(std::size_t n) { u32(static_cast<std::uint32_t>(n)); }
    void str(std::string_view s) {
        count(s.size());
        out_.insert(out_.end(), s.begin(), s.end());
    }
    void bytes(std::span<const std::uint8_t> b) { out_.insert(out_.end(), b.begin(), b.end()); }
    [[nodiscard]] std::vector<std::uint8_t>& out() noexcept { return out_; }

private:
    void le(std::uint64_t v, unsigned n);

    std::vector<std::uint8_t> out_;
};

// Reader with bounds: any read outside the buffer marks the error and returns 0.
class ByteReader {
public:
    explicit ByteReader(std::span<const std::uint8_t> in) : in_(in) {}

    std::uint8_t u8() { return static_cast<std::uint8_t>(le(1)); }
    std::uint32_t u32() { return static_cast<std::uint32_t>(le(sizeof(std::uint32_t))); }
    std::int32_t i32() { return static_cast<std::int32_t>(u32()); }
    std::uint64_t u64() { return le(sizeof(std::uint64_t)); }
    // Number of elements of at least min_bytes each: it cannot exceed what is left.
    std::size_t count(std::size_t min_bytes);
    std::string str();
    [[nodiscard]] bool ok() const noexcept { return ok_; }
    [[nodiscard]] std::size_t remaining() const noexcept { return in_.size() - pos_; }

private:
    std::uint64_t le(unsigned n);

    std::span<const std::uint8_t> in_;
    std::size_t pos_ = 0;
    bool ok_ = true;
};

void write_command(ByteWriter& w, const sim::Command& c);
// False if the bytes do not form a valid order (truncated or of an unknown type).
bool read_command(ByteReader& r, sim::Command& c);

}  // namespace realms::game
