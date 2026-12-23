module;
#include <concepts>
#include <cstdint>
#include <format>
#include <iterator>
#include <string_view>

#include <EASTL/string_view.h>
#include <EASTL/unique_ptr.h>
#include <EASTL/utility.h>

/**
 * Buffered, allocation-free ANSI console logger built on `std::format`.
 */
export module logger;
import aliases;

export namespace debug {

  /// Severity classification controlling ANSI prefix styling in `Logger`.
  enum class LogLevel : uint8_t {
    Info,
    Warn,
    Error,
    Success,
    Critical,
    Debug,
  };

  /**
   * Buffered stderr NVI logger interface.
   *
   * Formats strings and arguments directly into a fixed internal scratch buffer
   * without heap allocations, flushing to `stderr` when full or on `flush()`.
   */
  class Logger {
  public:
    Logger() = default;
    Logger(const Logger&) = delete;
    Logger& operator=(const Logger&) = delete;
    virtual ~Logger() = default;

    /// Creates an owned buffered stderr logger instance.
    [[nodiscard]] static eastl::unique_ptr<Logger> create();

    /// Appends raw text directly into the internal scratch buffer.
    template <std::convertible_to<eastl::string_view> T>
    void push_str(T&& str) {
      do_push_str(eastl::string_view(eastl::forward<T>(str)));
    }

    /// Formats arguments into the buffer without a prefix or newline.
    template <typename... Args>
    void log(std::format_string<Args...> fmt, Args&&... args) {
      auto raw = fmt.get();
      do_vformat(
        eastl::string_view(raw.data(), raw.size()),
        std::make_format_args(args...)
      );
    }

    /// Formats arguments followed by a newline without a level prefix.
    template <typename... Args>
    void logln(std::format_string<Args...> fmt, Args&&... args) {
      auto raw = fmt.get();
      do_vformat(
        eastl::string_view(raw.data(), raw.size()),
        std::make_format_args(args...)
      );
      new_line();
    }

    /// Logs a formatted `Info` entry and returns `*this` for chaining.
    template <typename... Args>
    Logger& info(std::format_string<Args...> fmt, Args&&... args) {
      auto raw = fmt.get();
      return print_leveled(
        LogLevel::Info,
        eastl::string_view(raw.data(), raw.size()),
        std::make_format_args(args...)
      );
    }

    /// Logs a formatted `Warn` entry and returns `*this` for chaining.
    template <typename... Args>
    Logger& warn(std::format_string<Args...> fmt, Args&&... args) {
      auto raw = fmt.get();
      return print_leveled(
        LogLevel::Warn,
        eastl::string_view(raw.data(), raw.size()),
        std::make_format_args(args...)
      );
    }

    /// Logs a formatted `Error` entry and returns `*this` for chaining.
    template <typename... Args>
    Logger& error(std::format_string<Args...> fmt, Args&&... args) {
      auto raw = fmt.get();
      return print_leveled(
        LogLevel::Error,
        eastl::string_view(raw.data(), raw.size()),
        std::make_format_args(args...)
      );
    }

    /// Logs a formatted `Success` entry and returns `*this` for chaining.
    template <typename... Args>
    Logger& success(std::format_string<Args...> fmt, Args&&... args) {
      auto raw = fmt.get();
      return print_leveled(
        LogLevel::Success,
        eastl::string_view(raw.data(), raw.size()),
        std::make_format_args(args...)
      );
    }

    /// Logs a formatted `Critical` entry and returns `*this` for chaining.
    template <typename... Args>
    Logger& critical(std::format_string<Args...> fmt, Args&&... args) {
      auto raw = fmt.get();
      return print_leveled(
        LogLevel::Critical,
        eastl::string_view(raw.data(), raw.size()),
        std::make_format_args(args...)
      );
    }

    /// Logs a formatted `Debug` entry and returns `*this` for chaining.
    template <typename... Args>
    Logger& debug(std::format_string<Args...> fmt, Args&&... args) {
      auto raw = fmt.get();
      return print_leveled(
        LogLevel::Debug,
        eastl::string_view(raw.data(), raw.size()),
        std::make_format_args(args...)
      );
    }

    /// Appends a newline character to the buffer.
    void new_line() {
      do_new_line();
    }

    /// Flushes any buffered output to `stderr`.
    void flush() {
      do_flush();
    }

  private:
    virtual void do_new_line() = 0;
    virtual void do_flush() = 0;
    virtual void do_begin_entry(LogLevel lvl) = 0;
    virtual void do_end_entry() = 0;
    virtual void do_push_str(eastl::string_view str) = 0;
    virtual void do_vformat(
      eastl::string_view fmt,
      std::format_args args
    ) = 0;

    Logger& print_leveled(
      LogLevel lvl,
      eastl::string_view fmt,
      std::format_args args
    ) {
      do_begin_entry(lvl);
      do_vformat(fmt, args);
      do_end_entry();
      return *this;
    }
  };

} // export namespace debug
