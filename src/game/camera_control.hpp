#pragma once

// Camera scrolling by keyboard and by screen edge. No SDL: the input
// arrives already translated, so it is tested with synthetic states.

#include "game/config.hpp"
#include "render/projection.hpp"

namespace realms::game {

struct CameraInput {
    bool left = false;
    bool right = false;
    bool up = false;
    bool down = false;
    // Mouse position in window pixels; it only counts if mouse_in_window.
    render::Vec2 mouse;
    bool mouse_in_window = false;
};

// Camera displacement in world pixels for a frame of dt_s seconds.
// Keyboard and edge add up per axis, capped at the larger of the two speeds.
[[nodiscard]] render::Vec2 camera_scroll(const CameraConfig& cfg, const CameraInput& in, render::Vec2 screen,
                                         float dt_s) noexcept;

}  // namespace realms::game
