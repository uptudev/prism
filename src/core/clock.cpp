module;
#include <chrono>
#include <cstdint>

/**
 * OS timer resolution control and hybrid sleep/spin frame pacing.
 */
export module clock;
import aliases;

export namespace core {
  /** Emits a short hardware spin-wait hint (`_mm_pause` / `pause`, or `yield` fallback). */
  inline void cpu_pause();

  /**
   * RAII guard for raising the Windows multimedia timer resolution (`timeBeginPeriod`).
   * No-op on non-Windows platforms.
   */
  class FrameTimer {
  public:
    ~FrameTimer();

    FrameTimer(const FrameTimer&) = delete;
    FrameTimer& operator=(const FrameTimer&) = delete;

    static FrameTimer init(uint32_t period_ms = 1) { return FrameTimer(period_ms); }

  private:
    explicit FrameTimer(uint32_t period_ms = 1);
    uint32_t period_ms_;
  };

  /**
   * Hybrid sleep + spin-wait frame pacer with clamped delta-time.
   */
  class FramePacer {
  public:
    using Clock = std::chrono::steady_clock;

    /**
     * Marks the start of a frame and returns delta-time in seconds, clamped to `max_dt`.
     * Returns the nominal target frame duration on the very first frame.
     */
    float begin_frame();

    /**
     * Waits until the next target frame boundary.
     * Sleeps for the bulk of the remaining window, then spin-waits the final ~200us
     * to absorb OS scheduler wake jitter.
     */
    void end_frame();

    static FramePacer init(uint32_t target_fps = 300, float max_dt = 0.05f) {
      return FramePacer(target_fps, max_dt);
    }

  private:
    explicit FramePacer(uint32_t target_fps = 300, float max_dt = 0.05f);

    Clock::duration target_frame_time_;
    float max_dt_;
    Clock::time_point last_frame_time_;
    Clock::time_point next_frame_time_;
    bool first_frame_ = true;
  };
} // export namespace core
