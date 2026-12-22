module;
#include <cstdint>
#include <format>
#include <iterator>
#include <string_view>
#include <type_traits>
#include <utility>

/**
 * Buffered, allocation-free ANSI console logger built on `std::format`.
 */
export module logger;
import aliases;

export namespace debug {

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
   * Formats strings and arguments directly into a fixed internal scratch buffer
   * without heap allocations, flushing to `stderr` when full or on explicit `flush()`.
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

    /** Formats arguments into the buffer without a level prefix or trailing newline. */
    template <typename... Args>
    void log(std::format_string<Args...> fmt, Args&&... args) {
      vformat_impl(fmt.get(), std::make_format_args(args...));
    }

    /** Formats arguments followed by a newline without a level prefix. */
    template <typename... Args>
    void logln(std::format_string<Args...> fmt, Args&&... args) {
      vformat_impl(fmt.get(), std::make_format_args(args...));
      new_line();
    }

    template <typename... Args>
    Logger& info(std::format_string<Args...> fmt, Args&&... args) {
      return print_leveled(LogLevel::Info, fmt.get(), std::make_format_args(args...));
    }

    template <typename... Args>
    Logger& warn(std::format_string<Args ...> fmt, Args&&... args) {
      return print_leveled(LogLevel::Warn, fmt.get(), std::make_format_args(args...));
    }

    template <typename... Args>
    Logger& error(std::format_string<Args...> fmt, Args&&... args) {
      return print_leveled(LogLevel::Error, fmt.get(), std::make_format_args(args...));
    }

    template <typename... Args>
    Logger& success(std::format_string<Args...> fmt, Args&&... args) {
      return print_leveled(LogLevel::Success, fmt.get(), std::make_format_args(args...));
    }

    template <typename... Args>
    Logger& critical(std::format_string<Args...> fmt, Args&&... args) {
      return print_leveled(LogLevel::Critical, fmt.get(), std::make_format_args(args...));
    }

    template <typename... Args>
    Logger& debug(std::format_string<Args...> fmt, Args&&... args) {
      return print_leveled(LogLevel::Debug, fmt.get(), std::make_format_args(args...));
    }

    virtual void new_line() = 0;
    virtual void flush() = 0;

  protected:
    virtual void begin_entry(LogLevel lvl) = 0;
    virtual void end_entry() = 0;
    virtual void push_str_impl(std::string_view str) = 0;
    virtual void vformat_impl(std::string_view fmt, std::format_args args) = 0;

  private:
    Logger& print_leveled(LogLevel lvl, std::string_view fmt, std::format_args args) {
      begin_entry(lvl);
      vformat_impl(fmt, args);
      end_entry();
      return *this;
    }
  };

} // export namespace debug
