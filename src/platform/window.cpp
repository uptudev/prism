module;
#include <cstdint>
#include <string_view>

#include <EASTL/string.h>
#include <EASTL/string_view.h>
#include <EASTL/unique_ptr.h>
#include <SDL3/SDL.h>
#include <tracy/Tracy.hpp>

module window;
import aliases;
import debug;

namespace platform {

  /// Concrete `Window` backed by `SDL_Window`.
  class WindowImpl final : public Window {
    SDL_Window* handle_ = nullptr;

  public:
    WindowImpl(debug::Logger& logger, const WindowConfig& cfg) {
      if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) {
        logger.critical("SDL_Init failed: {}", SDL_GetError()).flush();
        return;
      }

      SDL_WindowFlags flags = 0;
      if (cfg.resizable) flags |= SDL_WINDOW_RESIZABLE;
      if (cfg.high_dpi) flags |= SDL_WINDOW_HIGH_PIXEL_DENSITY;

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
      logger.success(
        "Created SDL3 window '{}' ({}x{})",
        std::string_view(cfg.title.data(), cfg.title.size()),
        cfg.width,
        cfg.height
      ).flush();
    }

    ~WindowImpl() override {
      if (handle_) {
        SDL_DestroyWindow(handle_);
        handle_ = nullptr;
        SDL_Quit();
      }
    }

  private:
    void do_poll_events(
      WindowState& win_state,
      InputState& input
    ) noexcept override {
      ZoneScopedN("Window::poll_events");

      // Clear frame-scoped edges/deltas only; `fixed_*` fields stay latched
      // until `consume_fixed_step()`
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
              if (sc < InputState::KEY_COUNT) {
                input.key_down[sc] = 1;
                input.frame_key_pressed[sc] = 1;
                input.fixed_key_pressed[sc] = 1;
              }
            }
            break;
          }

          case SDL_EVENT_KEY_UP: {
            const usize sc = static_cast<usize>(ev.key.scancode);
            if (sc < InputState::KEY_COUNT) {
              input.key_down[sc] = 0;
              input.frame_key_released[sc] = 1;
              input.fixed_key_released[sc] = 1;
            }
            break;
          }

          case SDL_EVENT_MOUSE_BUTTON_DOWN: {
            const usize btn = static_cast<usize>(ev.button.button);
            if (btn < InputState::MOUSE_COUNT) {
              input.mouse_down[btn] = 1;
              input.frame_mouse_pressed[btn] = 1;
              input.fixed_mouse_pressed[btn] = 1;
            }
            break;
          }

          case SDL_EVENT_MOUSE_BUTTON_UP: {
            const usize btn = static_cast<usize>(ev.button.button);
            if (btn < InputState::MOUSE_COUNT) {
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
        int w = 0;
        int h = 0;
        int fbw = 0;
        int fbh = 0;
        SDL_GetWindowSize(handle_, &w, &h);
        SDL_GetWindowSizeInPixels(handle_, &fbw, &fbh);
        win_state.width = static_cast<uint32_t>(w);
        win_state.height = static_cast<uint32_t>(h);
        win_state.fb_width = static_cast<uint32_t>(fbw);
        win_state.fb_height = static_cast<uint32_t>(fbh);
      }
    }

    void do_set_title(eastl::string_view title) noexcept override {
      if (!handle_) return;
      eastl::string title_z(title.data(), title.size());
      SDL_SetWindowTitle(handle_, title_z.c_str());
    }

    void do_set_relative_mouse_mode(bool enabled) noexcept override {
      if (!handle_) return;
      SDL_SetWindowRelativeMouseMode(handle_, enabled);
    }

    void* do_native_handle() const noexcept override {
      return handle_;
    }

    bool do_is_valid() const noexcept override {
      return handle_ != nullptr;
    }
  };

  eastl::unique_ptr<Window> Window::create(
    debug::Logger& logger,
    const WindowConfig& cfg
  ) {
    return eastl::make_unique<WindowImpl>(logger, cfg);
  }

} // namespace platform
