module;
#include <array>
#include <cstdint>
#include <string_view>

/**
 * SDL3 window lifecycle and per-frame / fixed-step keyboard and mouse input state.
 */
export module window;
import aliases;

export namespace platform {

  /** Compact scancode indices matching SDL3 `SDL_Scancode` values (0..511). */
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

  enum class MouseButton : uint8_t {
    Left = 1,
    Middle = 2,
    Right = 3,
    X1 = 4,
    X2 = 5,
    Count = 8
  };

  struct WindowConfig {
    std::string_view title = "Prism";
    uint32_t width = 1280;
    uint32_t height = 720;
    bool resizable = true;
    bool high_dpi = true;
  };

  /**
   * Injectable ECS resource (`Res<WindowState>`) reflecting current window dimensions and flags.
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
   * - Frame-scoped edges/deltas (cleared on `poll_events()`, for variable-dt `with_par` systems)
   * - Fixed-step latched edges/deltas (cleared on `consume_fixed_step()`, for `with_fixed` systems)
   */
  struct InputState {
    static constexpr usize kKeyCount = static_cast<usize>(Key::Count);
    static constexpr usize kMouseCount = static_cast<usize>(MouseButton::Count);

    // Live held states
    std::array<uint8_t, kKeyCount> key_down{};
    std::array<uint8_t, kMouseCount> mouse_down{};

    // Frame-scoped edges & deltas (reset every `poll_events()`)
    std::array<uint8_t, kKeyCount> frame_key_pressed{};
    std::array<uint8_t, kKeyCount> frame_key_released{};
    std::array<uint8_t, kMouseCount> frame_mouse_pressed{};
    std::array<uint8_t, kMouseCount> frame_mouse_released{};
    float mouse_x = 0.0f;
    float mouse_y = 0.0f;
    float frame_mouse_dx = 0.0f;
    float frame_mouse_dy = 0.0f;
    float frame_scroll_x = 0.0f;
    float frame_scroll_y = 0.0f;

    // Fixed-step latched edges & deltas (accumulated until `consume_fixed_step()`)
    std::array<uint8_t, kKeyCount> fixed_key_pressed{};
    std::array<uint8_t, kKeyCount> fixed_key_released{};
    std::array<uint8_t, kMouseCount> fixed_mouse_pressed{};
    std::array<uint8_t, kMouseCount> fixed_mouse_released{};
    float fixed_mouse_dx = 0.0f;
    float fixed_mouse_dy = 0.0f;
    float fixed_scroll_x = 0.0f;
    float fixed_scroll_y = 0.0f;

    // --- Held Queries (safe in both `with_fixed` and `with_par`) ---
    [[nodiscard]] constexpr bool is_key_down(Key k) const noexcept {
      return key_down[static_cast<usize>(k)] != 0;
    }
    [[nodiscard]] constexpr bool is_mouse_down(MouseButton b) const noexcept {
      return mouse_down[static_cast<usize>(b)] != 0;
    }

    // --- Fixed-Step Latched Queries (use inside `with_fixed`) ---
    [[nodiscard]] constexpr bool is_key_pressed(Key k) const noexcept {
      return fixed_key_pressed[static_cast<usize>(k)] != 0;
    }
    [[nodiscard]] constexpr bool is_key_released(Key k) const noexcept {
      return fixed_key_released[static_cast<usize>(k)] != 0;
    }
    [[nodiscard]] constexpr bool is_mouse_pressed(MouseButton b) const noexcept {
      return fixed_mouse_pressed[static_cast<usize>(b)] != 0;
    }
    [[nodiscard]] constexpr bool is_mouse_released(MouseButton b) const noexcept {
      return fixed_mouse_released[static_cast<usize>(b)] != 0;
    }

    // --- Render-Frame Queries (use inside `with_par` / `with_sync` / main loop) ---
    [[nodiscard]] constexpr bool is_frame_key_pressed(Key k) const noexcept {
      return frame_key_pressed[static_cast<usize>(k)] != 0;
    }
    [[nodiscard]] constexpr bool is_frame_key_released(Key k) const noexcept {
      return frame_key_released[static_cast<usize>(k)] != 0;
    }
    [[nodiscard]] constexpr bool is_frame_mouse_pressed(MouseButton b) const noexcept {
      return frame_mouse_pressed[static_cast<usize>(b)] != 0;
    }
    [[nodiscard]] constexpr bool is_frame_mouse_released(MouseButton b) const noexcept {
      return frame_mouse_released[static_cast<usize>(b)] != 0;
    }

    /** Clears latched fixed-step edges and deltas at the end of a fixed simulation substep. */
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

  /**
   * RAII SDL3 Window & OS event pump.
   */
  class Window {
  public:
    explicit Window(const WindowConfig& cfg = {});
    ~Window();

    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;
    Window(Window&& other) noexcept;
    Window& operator=(Window&& other) noexcept;

    /** Pumps all pending OS events and updates `win_state` and `input` for the new frame. */
    void poll_events(WindowState& win_state, InputState& input) noexcept;

    void set_title(std::string_view title) noexcept;
    void set_relative_mouse_mode(bool enabled) noexcept;

    /** Opaque `SDL_Window*` handle for `SDL_ClaimWindowForGPUDevice`. */
    [[nodiscard]] void* native_handle() const noexcept { return handle_; }
    [[nodiscard]] bool is_valid() const noexcept { return handle_ != nullptr; }

  private:
    void* handle_ = nullptr;
  };

} // export namespace platform
