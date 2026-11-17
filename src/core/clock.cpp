module;
#include <chrono>
#include <cstdint>

export module clock;
import aliases;

export namespace core {
  class ScopedHighResTimer {
  public:
    explicit ScopedHighResTimer(uint32_t period_ms = 1);
    ~ScopedHighResTimer();

    ScopedHighResTimer(const ScopedHighResTimer&) = delete;
    ScopedHighResTimer& operator=(const ScopedHighResTimer&) = delete;

  private:
    uint32_t period_ms_;
  };

  // Hybrid sleep + spin-wait frame pacer with clamped delta-time
  class FramePacer {
  public:
    using Clock = std::chrono::steady_clock;

    explicit FramePacer(uint32_t target_fps = 300, float max_dt = 0.05f);

    // Call at the start of each frame; returns clamped dt in seconds
    float begin_frame();

    // Call at the end of each frame to sleep/spin until target frame boundary
    void end_frame();

  private:
    Clock::duration target_frame_time_;
    float max_dt_;
    Clock::time_point last_frame_time_;
    Clock::time_point next_frame_time_;
    bool first_frame_ = true;
  };
} // export namespace core
