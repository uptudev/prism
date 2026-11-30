module;
#include <cstring>
#include <format>
#include <iostream>
#include <iterator>
#include <string_view>

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>
#endif

#include <EASTL/array.h>

module logger;
import aliases;

namespace debug {

  /** Concrete `Logger` backed by a 1 KiB ring/chunk buffer writing to `std::cerr`. */
  class LoggerImpl final : public Logger {
    eastl::array<char, 1024> buffer;
    usize index = 0;

    /** Output iterator writing single characters directly into `LoggerImpl::buffer`. */
    struct BufferOutIter {
      using difference_type = std::ptrdiff_t;

      LoggerImpl* self;

      BufferOutIter& operator=(char c) {
        if (self->index == self->buffer.size()) {
          self->flush();
        }
        self->buffer[self->index++] = c;
        return *this;
      }

      BufferOutIter& operator*() { return *this; }
      BufferOutIter& operator++() { return *this; }
      BufferOutIter operator++(int) { return *this; }
    };

  public:
    LoggerImpl() {
#ifdef _WIN32
      // god I fucking hate powershell ruining my ANSI codes
      if (HANDLE hErr = GetStdHandle(STD_ERROR_HANDLE); hErr != INVALID_HANDLE_VALUE) {
        DWORD mode = 0;
        if (GetConsoleMode(hErr, &mode)) {
          SetConsoleMode(hErr, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
        }
      }
#endif
    }
    ~LoggerImpl() override { flush(); }

    void new_line() override { push_str_impl("\n"); }

    void flush() override {
      if (index == 0) return;
      std::cerr << std::string_view(buffer.data(), index);
      index = 0;
    }

  protected:
    void begin_entry(LogLevel lvl) override {
      switch (lvl) {
        case LogLevel::Info:     push_str_impl("[\x1b[1;34m*\x1b[0m] \x1b[34m"); break;
        case LogLevel::Warn:     push_str_impl("[\x1b[1;33m~\x1b[0m] \x1b[33m"); break;
        case LogLevel::Error:    push_str_impl("[\x1b[1;31m!\x1b[0m] \x1b[1;31m"); break;
        case LogLevel::Success:  push_str_impl("[\x1b[1;32m+\x1b[0m] \x1b[1;32m"); break;
        case LogLevel::Critical: push_str_impl("[\x1b[1;41;97m%\x1b[0m] \x1b[1;41;97m"); break;
        case LogLevel::Debug:    push_str_impl("[\x1b[1;95m?\x1b[0m] \x1b[95m"); break;
      }
    }

    void end_entry() override {
      push_str_impl("\x1b[0m\n");
    }

    void push_str_impl(std::string_view str) override {
      // chunk-copy until `str` is drained, flushing whenever the 1 KiB buffer fills
      while (!str.empty()) {
        const usize remaining = buffer.size() - index;
        if (remaining == 0) {
          flush();
          continue;
        }
        const usize to_copy = str.size() < remaining ? str.size() : remaining;
        std::memcpy(buffer.data() + index, str.data(), to_copy);
        index += to_copy;
        str.remove_prefix(to_copy);
      }
    }

    void vformat_impl(std::string_view fmt, std::format_args args) override {
      std::vformat_to(BufferOutIter{this}, fmt, args);
    }
  };

  Logger& Logger::init() {
    static LoggerImpl instance;
    return instance;
  }

} // namespace debug
