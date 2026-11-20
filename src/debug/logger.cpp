module;
#include <charconv>
#include <concepts>
#include <cstdint>
#include <string_view>
#include <utility>

#include <EASTL/array.h>

/**
 * Buffered, allocation-free ANSI console logger built on `std::to_chars`.
 */
export module logger;
import aliases;

export namespace debug {

  template <typename T>
  using CleanType = std::remove_cvref_t<T>;

  /** Numeric types formatted via `std::to_chars` (excludes `bool` and `char`). */
  template <typename T>
  concept Arithmetic = std::is_arithmetic_v<CleanType<T>>
    && !std::same_as<CleanType<T>, bool>
    && !std::same_as<CleanType<T>, char>;

  template <typename T>
  concept Loggable = std::convertible_to<T, std::string_view> || Arithmetic<T>;

  enum class LogLevel : uint8_t {
    Info,
    Warn,
    Error,
    Success,
    Critical,
    Debug,
  };

  /**
   * Buffered stderr logger interface.
   *
   * Formats strings and numbers into a fixed internal scratch buffer without
   * heap allocations, flushing to `stderr` when full or on explicit `flush()`.
   */
  struct Logger {
  public:
    Logger() = default;
    Logger(const Logger&) = delete;
    Logger& operator=(const Logger&) = delete;
    virtual ~Logger() = default;

    /** Returns the process-wide singleton logger instance. */
    static Logger& init();

    template <std::convertible_to<std::string_view> T>
    void push_str(T&& str) {
      push_str_impl(std::string_view(std::forward<T>(str)));
    }

    /** Formats an arithmetic value into a 64-byte stack buffer (fixed precision for floats). */
    template <Arithmetic T>
    void push(T val, int precision = 5) {
      eastl::array<char, 64> buf;
      auto res = [&]() {
        if constexpr (std::floating_point<CleanType<T>>) {
          return std::to_chars(buf.data(), buf.data() + buf.size(), val, std::chars_format::fixed, precision);
        } else {
          return std::to_chars(buf.data(), buf.data() + buf.size(), val);
        }
      }();

      if (res.ec == std::errc()) {
        push_str_impl({buf.data(), static_cast<usize>(res.ptr - buf.data())});
      }
    }

    template <Loggable T>
    void push_arg(T&& arg) {
      if constexpr (std::convertible_to<T, std::string_view>) {
        push_str(std::forward<T>(arg));
      } else {
        push(arg);
      }
    }

    /** Appends arguments to the buffer without a level prefix or trailing newline. */
    template <Loggable... Args>
    void log(Args&&... args) {
      (push_arg(std::forward<Args>(args)), ...);
    }

    /** Appends arguments followed by a newline without a level prefix. */
    template <Loggable... Args>
    void logln(Args&&... args) {
      (push_arg(std::forward<Args>(args)), ...);
      new_line();
    }

    template <Loggable... Args> Logger& info(Args&&... args)     { return print_leveled(LogLevel::Info, std::forward<Args>(args)...); }
    template <Loggable... Args> Logger& warn(Args&&... args)     { return print_leveled(LogLevel::Warn, std::forward<Args>(args)...); }
    template <Loggable... Args> Logger& error(Args&&... args)    { return print_leveled(LogLevel::Error, std::forward<Args>(args)...); }
    template <Loggable... Args> Logger& success(Args&&... args)  { return print_leveled(LogLevel::Success, std::forward<Args>(args)...); }
    template <Loggable... Args> Logger& critical(Args&&... args) { return print_leveled(LogLevel::Critical, std::forward<Args>(args)...); }
    template <Loggable... Args> Logger& debug(Args&&... args)    { return print_leveled(LogLevel::Debug, std::forward<Args>(args)...); }

    virtual void new_line() = 0;
    virtual void flush() = 0;

  protected:
    virtual void begin_entry(LogLevel lvl) = 0;
    virtual void end_entry() = 0;
    virtual void push_str_impl(std::string_view str) = 0;

  private:
    template <Loggable... Args>
    Logger& print_leveled(LogLevel lvl, Args&&... args) {
      begin_entry(lvl);
      (push_arg(std::forward<Args>(args)), ...);
      end_entry();
      return *this;
    }
  };

} // export namespace debug
