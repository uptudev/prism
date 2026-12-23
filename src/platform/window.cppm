module;
#include <cstdint>

#include <EASTL/array.h>
#include <EASTL/string_view.h>
#include <EASTL/unique_ptr.h>

/**
 * SDL3 window lifecycle and per-frame / fixed-step keyboard and mouse input
 * state.
 */
export module window;
import aliases;
import debug;

export namespace platform {

  /// Compact scancode indices matching SDL3 `SDL_Scancode` values (0..511).
  enum class Key : uint16_t {
    Unknown = 0,
    A = 4, B = 5, C = 6, D = 7, E = 8, F = 9, G = 10, H = 11, I = 12,
    J = 13, K = 14, L = 15, M = 16, N = 17, O = 18, P = 19, Q = 20, R = 21,
    S = 22, T = 23, U = 24, V = 25, W = 26, X = 27, Y = 28, Z = 29,
    Num1 = 30, Num2 = 31, Num3 = 32, Num4 = 33, Num5 = 34,
    Num6 = 35, Num7 = 36, Num8 = 37, Num9 = 38, Num0 = 39,
    Return = 40, Escape = 41, Backspace = 42, Tab = 43, Space = 44,
    Right = 79, Left = 80, Down = 81, Up = 82,
    LCtrl = 224, LShift = 225, LAlt = 226,
    RCtrl = 228, RShift = 229, RAlt = 230,
    Count = 512
  };

  /// Mouse button indices matching SDL3 button constants.
  enum class MouseButton : uint8_t {
    Left = 1,
    Middle = 2,
    Right = 3,
    X1 = 4,
    X2 = 5,
    Count = 8
  };

  /// Initial window creation parameters passed to `Window::create`.
  struct WindowConfig {
    eastl::string_view title = "Prism";
    uint32_t width = 1280;
    uint32_t height = 720;
    bool resizable = true;
    bool high_dpi = true;
  };

  /**
   * Injectable ECS resource (`Res<WindowState>`) reflecting current window
   * dimensions and flags.
   */
  struct WindowState {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t fb_width = 0;
    uint32_t fb_height = 0;
    bool should_close = false;
    bool minimized = false;
    bool resized = false;
    bool focused = true;
  };

  /**
   * Injectable ECS resource (`Res<InputState>`) holding both:
   * - Frame-scoped edges/deltas (cleared on `poll_events()`)
   * - Fixed-step latched edges/deltas (cleared on `consume_fixed_step()`)
   */
  struct InputState {
    static constexpr usize KEY_COUNT = static_cast<usize>(Key::Count);
    static constexpr usize MOUSE_COUNT = static_cast<usize>(MouseButton::Count);

    // Live held states
    eastl::array<uint8_t, KEY_COUNT> key_down{};
    eastl::array<uint8_t, MOUSE_COUNT> mouse_down{};

    // Frame-scoped edges & deltas (reset every `poll_events()`)
    eastl::array<uint8_t, KEY_COUNT> frame_key_pressed{};
    eastl::array<uint8_t, KEY_COUNT> frame_key_released{};
    eastl::array<uint8_t, MOUSE_COUNT> frame_mouse_pressed{};
    eastl::array<uint8_t, MOUSE_COUNT> frame_mouse_released{};
    float mouse_x = 0.0f;
    float mouse_y = 0.0f;
    float frame_mouse_dx = 0.0f;
    float frame_mouse_dy = 0.0f;
    float frame_scroll_x = 0.0f;
    float frame_scroll_y = 0.0f;

    // Fixed-step latched edges & deltas (until `consume_fixed_step()`)
    eastl::array<uint8_t, KEY_COUNT> fixed_key_pressed{};
    eastl::array<uint8_t, KEY_COUNT> fixed_key_released{};
    eastl::array<uint8_t, MOUSE_COUNT> fixed_mouse_pressed{};
    eastl::array<uint8_t, MOUSE_COUNT> fixed_mouse_released{};
    float fixed_mouse_dx = 0.0f;
    float fixed_mouse_dy = 0.0f;
    float fixed_scroll_x = 0.0f;
    float fixed_scroll_y = 0.0f;

    // Held queries (safe in both `with_fixed` and `with_par`)
    [[nodiscard]] constexpr bool is_key_down(Key k) const noexcept {
      return key_down[static_cast<usize>(k)] != 0;
    }

    [[nodiscard]] constexpr bool is_mouse_down(MouseButton b) const noexcept {
      return mouse_down[static_cast<usize>(b)] != 0;
    }

    // Fixed-step latched queries (use inside `with_fixed`)
    [[nodiscard]] constexpr bool is_key_pressed(Key k) const noexcept {
      return fixed_key_pressed[static_cast<usize>(k)] != 0;
    }

    [[nodiscard]] constexpr bool is_key_released(Key k) const noexcept {
      return fixed_key_released[static_cast<usize>(k)] != 0;
    }

    [[nodiscard]] constexpr bool is_mouse_pressed(
      MouseButton b
    ) const noexcept {
      return fixed_mouse_pressed[static_cast<usize>(b)] != 0;
    }

    [[nodiscard]] constexpr bool is_mouse_released(
      MouseButton b
    ) const noexcept {
      return fixed_mouse_released[static_cast<usize>(b)] != 0;
    }

    // Render-frame queries (use inside `with_par` / `with_sync` / main loop)
    [[nodiscard]] constexpr bool is_frame_key_pressed(Key k) const noexcept {
      return frame_key_pressed[static_cast<usize>(k)] != 0;
    }

    [[nodiscard]] constexpr bool is_frame_key_released(Key k) const noexcept {
      return frame_key_released[static_cast<usize>(k)] != 0;
    }

    [[nodiscard]] constexpr bool is_frame_mouse_pressed(
      MouseButton b
    ) const noexcept {
      return frame_mouse_pressed[static_cast<usize>(b)] != 0;
    }

    [[nodiscard]] constexpr bool is_frame_mouse_released(
      MouseButton b
    ) const noexcept {
      return frame_mouse_released[static_cast<usize>(b)] != 0;
    }

    /**
     * Clears latched fixed-step edges and deltas at the end of a fixed
     * simulation substep.
     */
    void consume_fixed_step() noexcept {
      fixed_key_pressed.fill(0);
      fixed_key_released.fill(0);
      fixed_mouse_pressed.fill(0);
      fixed_mouse_released.fill(0);
      fixed_mouse_dx = 0.0f;
      fixed_mouse_dy = 0.0f;
      fixed_scroll_x = 0.0f;
      fixed_scroll_y = 0.0f;
    }
  };

  /// RAII NVI SDL3 window and OS event pump interface.
  class Window {
  public:
    Window() = default;
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;
    virtual ~Window() = default;

    /// Creates an owned OS window using `logger` for lifecycle diagnostics.
    [[nodiscard]] static eastl::unique_ptr<Window> create(
      debug::Logger& logger,
      const WindowConfig& cfg = {}
    );

    /**
     * Pumps all pending OS events and updates `win_state` and `input` for
     * the new frame.
     */
    void poll_events(WindowState& win_state, InputState& input) noexcept {
      do_poll_events(win_state, input);
    }

    /// Updates the OS window title bar text.
    void set_title(eastl::string_view title) noexcept {
      do_set_title(title);
    }

    /// Toggles relative mouse capture mode for first-person camera control.
    void set_relative_mouse_mode(bool enabled) noexcept {
      do_set_relative_mouse_mode(enabled);
    }

    /// Returns opaque `SDL_Window*` handle for `SDL_ClaimWindowForGPUDevice`.
    [[nodiscard]] void* native_handle() const noexcept {
      return do_native_handle();
    }

    /// Returns true if the underlying OS window initialized successfully.
    [[nodiscard]] bool is_valid() const noexcept {
      return do_is_valid();
    }

  private:
    virtual void do_poll_events(
      WindowState& win_state,
      InputState& input
    ) noexcept = 0;
    virtual void do_set_title(eastl::string_view title) noexcept = 0;
    virtual void do_set_relative_mouse_mode(bool enabled) noexcept = 0;
    virtual void* do_native_handle() const noexcept = 0;
    virtual bool do_is_valid() const noexcept = 0;
  };

} // export namespace platform
