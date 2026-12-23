module;
#include <chrono>
#include <cstdint>
#include <thread>

#if defined(_MSC_VER)
  #include <intrin.h>
#endif

#include <EASTL/unique_ptr.h>

/**
 * OS timer resolution control and hybrid sleep/spin frame pacing.
 */
export module clock;
import aliases;

export namespace core {

  /// Emits a short hardware spin-wait hint (`_mm_pause`, `pause`, or `yield`).
  inline void cpu_pause() noexcept {
#if defined(_MSC_VER)
    _mm_pause();
#elif defined(__x86_64__) || defined(_M_X64)
    __asm__ __volatile__("pause" ::: "memory");
#else
    std::this_thread::yield();
#endif
  }

  /// Per-frame timing and fixed-timestep telemetry snapshot.
  struct FrameStats {
    float work_ms = 0.0f;
    float total_ms = 0.0f;
    float fps = 0.0f;
    float fixed_dt = 1.0f / 120.0f;
    float alpha = 0.0f;
    uint32_t fixed_steps = 0;
  };

  /**
   * RAII NVI interface for raising the Windows multimedia timer resolution
   * (`timeBeginPeriod`). No-op on non-Windows platforms.
   */
  class FrameTimer {
  public:
    FrameTimer() = default;
    FrameTimer(const FrameTimer&) = delete;
    FrameTimer& operator=(const FrameTimer&) = delete;
    virtual ~FrameTimer() = default;

    /// Creates an owned RAII timer resolution guard.
    [[nodiscard]] static eastl::unique_ptr<FrameTimer> create(
      uint32_t period_ms = 1
    );
  };

  /**
   * Hybrid sleep + spin-wait NVI frame pacer interface with clamped delta-time.
   */
  class FramePacer {
  public:
    using Clock = std::chrono::steady_clock;

    FramePacer() = default;
    FramePacer(const FramePacer&) = delete;
    FramePacer& operator=(const FramePacer&) = delete;
    virtual ~FramePacer() = default;

    /// Creates an owned frame pacer instance.
    [[nodiscard]] static eastl::unique_ptr<FramePacer> create(
      uint32_t target_fps = 120,
      float max_dt = 0.0334f
    );

    /**
     * Marks the start of a frame and returns delta-time in seconds, clamped to
     * `max_dt`. Returns the nominal target frame duration on frame 0.
     */
    [[nodiscard]] float begin_frame() {
      return do_begin_frame();
    }

    /**
     * Waits until the next target frame boundary. Sleeps for the bulk of the
     * remaining window, then spin-waits the final ~200us to absorb OS jitter.
     */
    void end_frame() {
      do_end_frame();
    }

    /// Drains the timestep accumulator, counting fixed steps taken.
    [[nodiscard]] bool pop_fixed_step(
      float fixed_dt,
      uint32_t max_steps = 1
    ) noexcept {
      return do_pop_fixed_step(fixed_dt, max_steps);
    }

    /// Returns the latest frame timing statistics.
    [[nodiscard]] FrameStats stats() const noexcept {
      return do_stats();
    }

  private:
    virtual float do_begin_frame() = 0;
    virtual void do_end_frame() = 0;
    virtual bool do_pop_fixed_step(
      float fixed_dt,
      uint32_t max_steps
    ) noexcept = 0;
    virtual FrameStats do_stats() const noexcept = 0;
  };

} // export namespace core
