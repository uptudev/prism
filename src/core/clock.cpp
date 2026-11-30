module;
#include <chrono>
#include <cstdint>

/**
 * OS timer resolution control and hybrid sleep/spin frame pacing.
 */
export module clock;
import aliases;

export namespace core {
  inline void cpu_pause();

  struct FrameStats {
    float work_ms = 0.0f;
    float total_ms = 0.0f;
    float fps = 0.0f;
  };

  /**
   * RAII interface for raising the Windows multimedia timer resolution (`timeBeginPeriod`).
   * No-op on non-Windows platforms.
   */
  struct FrameTimer {
  public:
    FrameTimer() = default;
    FrameTimer(const FrameTimer&) = delete;
    FrameTimer& operator=(const FrameTimer&) = delete;
    virtual ~FrameTimer() = default;

    /** Returns the process-wide singleton timer guard instance. */
    static FrameTimer& init(uint32_t period_ms = 1);
  };

  /**
   * Hybrid sleep + spin-wait frame pacer interface with clamped delta-time.
   */
  struct FramePacer {
  public:
    using Clock = std::chrono::steady_clock;

    FramePacer() = default;
    FramePacer(const FramePacer&) = delete;
    FramePacer& operator=(const FramePacer&) = delete;
    virtual ~FramePacer() = default;

    /** Returns the process-wide singleton frame pacer instance. */
    static FramePacer& init(uint32_t target_fps = 128, float max_dt = 0.12f);

    /**
     * Marks the start of a frame and returns delta-time in seconds, clamped to `max_dt`.
     * Returns the nominal target frame duration on the very first frame.
     */
    virtual float begin_frame() = 0;

    /**
     * Waits until the next target frame boundary.
     * Sleeps for the bulk of the remaining window, then spin-waits the final ~200us
     * to absorb OS scheduler wake jitter.
     */
    virtual void end_frame() = 0;

    virtual FrameStats stats() const = 0;
  };

} // export namespace core
