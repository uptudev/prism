module;
#include <SDL3/SDL.h>
#include <EASTL/string.h>
#include <tracy/Tracy.hpp>
#include <string_view>

module window;
import aliases;
import debug;

namespace platform {

  Window::Window(const WindowConfig& cfg) {
    auto& logger = debug::Logger::init();

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) {
      logger.critical("SDL_Init failed: {}", SDL_GetError()).flush();
      return;
    }

    SDL_WindowFlags flags = 0;
    if (cfg.resizable) flags |= SDL_WINDOW_RESIZABLE;
    if (cfg.high_dpi)  flags |= SDL_WINDOW_HIGH_PIXEL_DENSITY;

    eastl::string title_z(cfg.title.data(), cfg.title.size());
    SDL_Window* win = SDL_CreateWindow(
      title_z.c_str(),
      static_cast<int>(cfg.width),
      static_cast<int>(cfg.height),
      flags
    );

    if (!win) {
      logger.critical("SDL_CreateWindow failed: {}", SDL_GetError()).flush();
      SDL_Quit();
      return;
    }

    handle_ = win;
    logger.success("Created SDL3 window '{}' ({}x{})", cfg.title, cfg.width, cfg.height).flush();
  }

  Window::~Window() {
    if (handle_) {
      SDL_DestroyWindow(static_cast<SDL_Window*>(handle_));
      handle_ = nullptr;
      SDL_Quit();
    }
  }

  Window::Window(Window&& other) noexcept : handle_(other.handle_) {
    other.handle_ = nullptr;
  }

  Window& Window::operator=(Window&& other) noexcept {
    if (this != &other) {
      if (handle_) {
        SDL_DestroyWindow(static_cast<SDL_Window*>(handle_));
        SDL_Quit();
      }
      handle_ = other.handle_;
      other.handle_ = nullptr;
    }
    return *this;
  }

  void Window::poll_events(WindowState& win_state, InputState& input) noexcept {
    ZoneScopedN("Window::poll_events");

    // Clear frame-scoped edges/deltas only; fixed_* fields stay latched until `consume_fixed_step()`
    input.frame_key_pressed.fill(0);
    input.frame_key_released.fill(0);
    input.frame_mouse_pressed.fill(0);
    input.frame_mouse_released.fill(0);
    input.frame_mouse_dx = 0.0f;
    input.frame_mouse_dy = 0.0f;
    input.frame_scroll_x = 0.0f;
    input.frame_scroll_y = 0.0f;
    win_state.resized = false;

    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
      switch (ev.type) {
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
          win_state.should_close = true;
          break;

        case SDL_EVENT_WINDOW_RESIZED:
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
          win_state.resized = true;
          break;

        case SDL_EVENT_WINDOW_MINIMIZED:
          win_state.minimized = true;
          break;

        case SDL_EVENT_WINDOW_RESTORED:
          win_state.minimized = false;
          break;

        case SDL_EVENT_WINDOW_FOCUS_GAINED:
          win_state.focused = true;
          break;

        case SDL_EVENT_WINDOW_FOCUS_LOST:
          win_state.focused = false;
          input.key_down.fill(0);
          input.mouse_down.fill(0);
          break;

        case SDL_EVENT_KEY_DOWN: {
          if (!ev.key.repeat) {
            const usize sc = static_cast<usize>(ev.key.scancode);
            if (sc < InputState::kKeyCount) {
              input.key_down[sc] = 1;
              input.frame_key_pressed[sc] = 1;
              input.fixed_key_pressed[sc] = 1;
            }
          }
          break;
        }

        case SDL_EVENT_KEY_UP: {
          const usize sc = static_cast<usize>(ev.key.scancode);
          if (sc < InputState::kKeyCount) {
            input.key_down[sc] = 0;
            input.frame_key_released[sc] = 1;
            input.fixed_key_released[sc] = 1;
          }
          break;
        }

        case SDL_EVENT_MOUSE_BUTTON_DOWN: {
          const usize btn = static_cast<usize>(ev.button.button);
          if (btn < InputState::kMouseCount) {
            input.mouse_down[btn] = 1;
            input.frame_mouse_pressed[btn] = 1;
            input.fixed_mouse_pressed[btn] = 1;
          }
          break;
        }

        case SDL_EVENT_MOUSE_BUTTON_UP: {
          const usize btn = static_cast<usize>(ev.button.button);
          if (btn < InputState::kMouseCount) {
            input.mouse_down[btn] = 0;
            input.frame_mouse_released[btn] = 1;
            input.fixed_mouse_released[btn] = 1;
          }
          break;
        }

        case SDL_EVENT_MOUSE_MOTION:
          input.mouse_x = ev.motion.x;
          input.mouse_y = ev.motion.y;
          input.frame_mouse_dx += ev.motion.xrel;
          input.frame_mouse_dy += ev.motion.yrel;
          input.fixed_mouse_dx += ev.motion.xrel;
          input.fixed_mouse_dy += ev.motion.yrel;
          break;

        case SDL_EVENT_MOUSE_WHEEL:
          input.frame_scroll_x += ev.wheel.x;
          input.frame_scroll_y += ev.wheel.y;
          input.fixed_scroll_x += ev.wheel.x;
          input.fixed_scroll_y += ev.wheel.y;
          break;

        default:
          break;
      }
    }

    if (handle_) {
      auto* win = static_cast<SDL_Window*>(handle_);
      int w = 0, h = 0, fbw = 0, fbh = 0;
      SDL_GetWindowSize(win, &w, &h);
      SDL_GetWindowSizeInPixels(win, &fbw, &fbh);
      win_state.width = static_cast<uint32_t>(w);
      win_state.height = static_cast<uint32_t>(h);
      win_state.fb_width = static_cast<uint32_t>(fbw);
      win_state.fb_height = static_cast<uint32_t>(fbh);
    }
  }

  void Window::set_title(std::string_view title) noexcept {
    if (!handle_) return;
    eastl::string title_z(title.data(), title.size());
    SDL_SetWindowTitle(static_cast<SDL_Window*>(handle_), title_z.c_str());
  }

  void Window::set_relative_mouse_mode(bool enabled) noexcept {
    if (!handle_) return;
    SDL_SetWindowRelativeMouseMode(static_cast<SDL_Window*>(handle_), enabled);
  }

} // namespace platform
