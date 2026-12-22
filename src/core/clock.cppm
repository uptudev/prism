 module;
#include <chrono>
#include <cstdint>
#include <thread>

#if defined(_MSC_VER)
  #include <intrin.h>
#endif

/**
 * OS timer resolution control and hybrid sleep/spin frame pacing.
 */
export module clock;
import aliases;

export namespace core {
  /** Emits a short hardware spin-wait hint (`_mm_pause` / `pause`, or `yield` fallback). */
  inline void cpu_pause() {
#if defined(_MSC_VER)
      _mm_pause();
#elif defined(__x86_64__) || defined(_M_X64)
      __asm__ __volatile__("pause" ::: "memory");
#else
      std::this_thread::yield();
#endif
  }

  struct FrameStats {
    float work_ms = 0.0f;
    float total_ms = 0.0f;
    float fps = 0.0f;
    float fixed_dt = 1.0f / 120.0f;
    float alpha = 0.0f;
    uint32_t fixed_steps = 0;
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
    static FramePacer& init(uint32_t target_fps = 120, float max_dt = 0.12f);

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

    /**
     * Drains the timestep accumulator, counting the number of fixed steps passed
     */
    virtual bool pop_fixed_step(float fixed_dt, uint32_t max_steps = 8) = 0;

    virtual FrameStats stats() const = 0;
  };

} // export namespace core
