#pragma once

// SDL initialisation, main window and reading of the input state. It is the
// only piece that calls SDL_Init.

#include <array>
#include <cstdint>
#include <expected>
#include <memory>
#include <string>

struct SDL_Window;
union SDL_Event;

namespace realms::platform {

struct WindowDesc {
    std::string title;
    std::int32_t width = 0;
    std::int32_t height = 0;
    bool fullscreen = false;  // F5
};

// Scroll keys: the configured ones (by default, arrows or WASD).
struct ScrollKeys {
    bool left = false;
    bool right = false;
    bool up = false;
    bool down = false;
};

struct MouseState {
    float x = 0.0f;  // logical window pixels
    float y = 0.0f;
    bool in_window = false;
};

class Window {
public:
    static std::expected<std::unique_ptr<Window>, std::string> create(const WindowDesc& desc);

    ~Window();
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;
    Window(Window&&) = delete;
    Window& operator=(Window&&) = delete;

    [[nodiscard]] SDL_Window* handle() const noexcept { return window_; }
    [[nodiscard]] bool minimized() const noexcept;

    // Pulls an event from the queue; false if none are left.
    bool poll_event(SDL_Event& event) const noexcept;
    [[nodiscard]] bool is_close_request(const SDL_Event& event) const noexcept;

    [[nodiscard]] ScrollKeys scroll_keys() const noexcept;
    // Camera keys (F5): left, right, up and down, and four other
    // alternatives, as key codes (scancode_from_name).
    void set_scroll_keys(const std::array<std::int32_t, 8>& codes) noexcept { scroll_codes_ = codes; }
    // Pantalla (F5).
    void set_size(std::int32_t width, std::int32_t height) noexcept;
    void set_fullscreen(bool fullscreen) noexcept;
    [[nodiscard]] bool shift_held() const noexcept;
    [[nodiscard]] bool ctrl_held() const noexcept;
    [[nodiscard]] MouseState mouse() const noexcept;

private:
    explicit Window(SDL_Window* window) noexcept : window_(window) {}

    SDL_Window* window_ = nullptr;
    std::array<std::int32_t, 8> scroll_codes_{-1, -1, -1, -1, -1, -1, -1, -1};
};

// Key code of an SDL name ("A", "Left", "F5"); -1 if it does not exist. And the other way round.
[[nodiscard]] std::int32_t scancode_from_name(const std::string& name) noexcept;
[[nodiscard]] std::string scancode_name(std::int32_t code);

// Monotonic clock in nanoseconds since SDL started.
[[nodiscard]] std::uint64_t now_ns() noexcept;

// Folder of the executable, with a trailing separator. Empty if the platform does not know it.
[[nodiscard]] std::string executable_dir();

}  // namespace realms::platform
