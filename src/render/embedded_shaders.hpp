#pragma once

// Shader binaries generated at build time (cmake/Shaders.cmake) from
// src/render/shaders/*.hlsl. An empty span means the format was not compiled on
// this platform (DXIL only exists on Windows).

#include <cstdint>
#include <span>

namespace realms::render::shaders {

std::span<const std::uint8_t> sprite_vert_spirv();
std::span<const std::uint8_t> sprite_vert_dxil();
std::span<const std::uint8_t> sprite_frag_spirv();
std::span<const std::uint8_t> sprite_frag_dxil();

}  // namespace realms::render::shaders
