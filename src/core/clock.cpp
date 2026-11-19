module;
#include <chrono>
#include <cstdint>

export module clock;
import aliases;

export namespace core {
  inline void cpu_pause();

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

  // Hybrid sleep + spin-wait frame pacer with clamped delta-time
  class FramePacer {
  public:
    using Clock = std::chrono::steady_clock;

    // Call at the start of each frame; returns clamped dt in seconds
    float begin_frame();

    // Call at the end of each frame to sleep/spin until target frame boundary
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
