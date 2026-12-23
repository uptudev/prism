module;
#include <cstddef>
#include <format>
#include <iostream>
#include <iterator>
#include <string_view>

#include <EASTL/algorithm.h>
#include <EASTL/array.h>
#include <EASTL/string_view.h>
#include <EASTL/unique_ptr.h>

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>
#endif

module logger;
import aliases;

namespace debug {

  /// Concrete `Logger` backed by a 1 KiB buffer writing to `std::cerr`.
  class LoggerImpl final : public Logger {
    eastl::array<char, 1024> buffer_{};
    usize index_ = 0;

    /// Output iterator writing characters directly into `LoggerImpl::buffer_`.
    struct BufferOutIter {
      using difference_type = std::ptrdiff_t;

      LoggerImpl* self;

      BufferOutIter& operator=(char c) {
        if (self->index_ == self->buffer_.size()) {
          self->do_flush();
        }
        self->buffer_[self->index_++] = c;
        return *this;
      }

      BufferOutIter& operator*() { return *this; }
      BufferOutIter& operator++() { return *this; }
      BufferOutIter operator++(int) { return *this; }
    };

  public:
    LoggerImpl() {
#ifdef _WIN32
      // Enable ANSI virtual terminal escape sequences on Windows consoles
      HANDLE h_err = GetStdHandle(STD_ERROR_HANDLE);
      if (h_err != INVALID_HANDLE_VALUE) {
        DWORD mode = 0;
        if (GetConsoleMode(h_err, &mode)) {
          SetConsoleMode(h_err, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
        }
      }
#endif
    }

    ~LoggerImpl() override {
      do_flush();
    }

  private:
    void do_new_line() override {
      do_push_str("\n");
    }

    void do_flush() override {
      if (index_ == 0) return;
      std::cerr << std::string_view(buffer_.data(), index_);
      index_ = 0;
    }

    void do_begin_entry(LogLevel lvl) override {
      switch (lvl) {
        case LogLevel::Info:
          do_push_str("[\x1b[1;34m*\x1b[0m] \x1b[34m");
          break;
        case LogLevel::Warn:
          do_push_str("[\x1b[1;33m~\x1b[0m] \x1b[33m");
          break;
        case LogLevel::Error:
          do_push_str("[\x1b[1;31m!\x1b[0m] \x1b[1;31m");
          break;
        case LogLevel::Success:
          do_push_str("[\x1b[1;32m+\x1b[0m] \x1b[1;32m");
          break;
        case LogLevel::Critical:
          do_push_str("[\x1b[1;41;97m%\x1b[0m] \x1b[1;41;97m");
          break;
        case LogLevel::Debug:
          do_push_str("[\x1b[1;95m?\x1b[0m] \x1b[95m");
          break;
      }
    }

    void do_end_entry() override {
      do_push_str("\x1b[0m\n");
    }

    void do_push_str(eastl::string_view str) override {
      // Chunk-copy until `str` is drained, flushing when the 1 KiB buffer fills
      while (!str.empty()) {
        const usize remaining = buffer_.size() - index_;
        if (remaining == 0) {
          do_flush();
          continue;
        }
        const usize to_copy = str.size() < remaining ? str.size() : remaining;
        eastl::copy_n(str.data(), to_copy, buffer_.data() + index_);
        index_ += to_copy;
        str.remove_prefix(to_copy);
      }
    }

    void do_vformat(eastl::string_view fmt, std::format_args args) override {
      std::vformat_to(
        BufferOutIter{this},
        std::string_view(fmt.data(), fmt.size()),
        args
      );
    }
  };

  eastl::unique_ptr<Logger> Logger::create() {
    return eastl::make_unique<LoggerImpl>();
  }

} // namespace debug
