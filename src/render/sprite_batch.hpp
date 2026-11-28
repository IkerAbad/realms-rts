#pragma once

// Sprite batch of a frame. Each sprite is a 28-byte instance that the
// vertex shader expands to a quad; the whole batch is drawn in a single call.

#include <cstdint>
#include <span>
#include <vector>

#include "render/atlas.hpp"
#include "render/projection.hpp"
#include "render/view_params.hpp"

namespace realms::render {

// Layout identical to the vertex shader input (sprite.vert.hlsl).
struct SpriteInstance {
    float x;  // top-left corner, screen pixels
    float y;
    float w;
    float h;
    std::uint16_t u0;  // UV normalizadas a 16 bits
    std::uint16_t v0;
    std::uint16_t u1;
    std::uint16_t v1;
    Rgba color;  // multiplica al texel
};
static_assert(sizeof(SpriteInstance) == 28, "must match the pipeline attributes");

class SpriteBatch {
public:
    void clear() noexcept { instances_.clear(); }

    void add(Vec2 top_left, Vec2 size, const AtlasRegion& region, Rgba color) {
        instances_.push_back({top_left.x, top_left.y, size.x, size.y, region.u0, region.v0, region.u1, region.v1,
                              color});
    }

    [[nodiscard]] std::span<const SpriteInstance> instances() const noexcept { return instances_; }
    [[nodiscard]] std::size_t size() const noexcept { return instances_.size(); }

private:
    std::vector<SpriteInstance> instances_;
};

}  // namespace realms::render
