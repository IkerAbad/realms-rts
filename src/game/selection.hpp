#pragma once

// Selection of entities with the mouse. It is the player's local state, not the
// simulation's: in lockstep (M8) what travels over the network are orders with the selected
// ids, never the selection itself.

#include <cstdint>
#include <span>
#include <vector>

#include "game/config.hpp"
#include "render/projection.hpp"

namespace realms::game {

// Entity already projected to the screen in the current frame.
struct ScreenEntity {
    std::uint32_t id = 0;
    render::Vec2 pos;
};

struct ScreenRect {
    render::Vec2 min;
    render::Vec2 max;

    [[nodiscard]] static ScreenRect from_corners(render::Vec2 a, render::Vec2 b) noexcept;
    [[nodiscard]] bool contains(render::Vec2 p) const noexcept {
        return p.x >= min.x && p.x <= max.x && p.y >= min.y && p.y <= max.y;
    }
};

class Selection {
public:
    explicit Selection(const SelectionConfig& cfg) noexcept : cfg_(cfg) {}

    void begin_drag(render::Vec2 at) noexcept;
    void update_drag(render::Vec2 at) noexcept;

    // Ends the drag. If it barely moved it counts as a click: it selects the nearest
    // entity within click_radius_px. With additive (Shift) it is added to the
    // current selection; otherwise, it replaces it.
    void end_drag(render::Vec2 at, bool additive, std::span<const ScreenEntity> entities);

    void clear() noexcept { selected_.clear(); }
    // Replaces the selection (control groups, double click). Sorts and removes duplicates.
    void set(std::vector<std::uint32_t> ids);

    // Removes from the selection whatever is no longer on screen as one's own (dead units).
    void retain(std::span<const ScreenEntity> alive);

    [[nodiscard]] bool dragging() const noexcept { return dragging_; }
    // Rectangle of the drag in progress, only if it has already passed the click threshold.
    [[nodiscard]] bool has_visible_rect() const noexcept;
    [[nodiscard]] ScreenRect drag_rect() const noexcept { return ScreenRect::from_corners(start_, current_); }

    // Selected ids, sorted and without duplicates.
    [[nodiscard]] const std::vector<std::uint32_t>& selected() const noexcept { return selected_; }
    [[nodiscard]] bool is_selected(std::uint32_t id) const noexcept;

private:
    [[nodiscard]] bool is_click() const noexcept;

    SelectionConfig cfg_;
    bool dragging_ = false;
    render::Vec2 start_;
    render::Vec2 current_;
    std::vector<std::uint32_t> selected_;
};

}  // namespace realms::game
