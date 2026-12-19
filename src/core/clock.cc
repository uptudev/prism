module;
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <thread>

#if defined(_WIN32)
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>
  #include <timeapi.h>
  #pragma comment(lib, "winmm.lib")
#endif

module clock;
import aliases;

namespace core {

  /** Concrete `FrameTimer` managing `timeBeginPeriod` / `timeEndPeriod` on Windows. */
  class FrameTimerImpl final : public FrameTimer {
    uint32_t period_ms_;

  public:
    explicit FrameTimerImpl(uint32_t period_ms) : period_ms_(period_ms) {
#if defined(_WIN32)
      timeBeginPeriod(period_ms_);
#endif
      }

    ~FrameTimerImpl() override {
#if defined(_WIN32)
      timeEndPeriod(period_ms_);
#endif
      }
  };

  /** Concrete `FramePacer` backed by `std::chrono::steady_clock`. */
  class FramePacerImpl final : public FramePacer {
    Clock::duration target_frame_time_;
    float max_dt_;
    float accumulator_ = 0.0f;
    Clock::time_point last_frame_time_;
    Clock::time_point next_frame_time_;
    bool first_frame_ = true;
    FrameStats stats_{};

  public:
    explicit FramePacerImpl(uint32_t target_fps, float max_dt)
    : target_frame_time_(std::chrono::nanoseconds(1'000'000'000 / target_fps)),
      max_dt_(max_dt),
      last_frame_time_(Clock::now()),
      next_frame_time_(last_frame_time_) {}

    float begin_frame() override {
      auto now = Clock::now();
      float dt = std::chrono::duration<float>(now - last_frame_time_).count();
      last_frame_time_ = now;

      // avoid a giant dt spike from startup/init overhead before frame 0
      if (first_frame_) {
        dt = std::chrono::duration<float>(target_frame_time_).count();
        first_frame_ = false;
      }

      stats_.total_ms = dt * 1000.0f;
      stats_.fps = (dt > 0.0f) ? (1.0f / dt) : 0.0f;
      stats_.fixed_steps = 0;

      dt = std::min(dt, max_dt_);
      accumulator_ += dt;
      next_frame_time_ += target_frame_time_;
      return dt;
    }

    void end_frame() override {
      auto now = Clock::now();
      stats_.work_ms = std::chrono::duration<float, std::milli>(now - last_frame_time_).count();
      if (now < next_frame_time_) {
        auto remaining = next_frame_time_ - now;
        // yield to the OS until 200us before the deadline, then busy-spin the tail
        if (remaining > std::chrono::microseconds(200)) {
          std::this_thread::sleep_for(remaining - std::chrono::microseconds(200));
        }
        while (Clock::now() < next_frame_time_) {
          cpu_pause();
        }
      } else {
        // fell behind schedule; reset target phase instead of trying to catch up
        next_frame_time_ = now;
      }
    }

    bool pop_fixed_step(float fixed_dt, uint32_t max_steps) override {
        stats_.fixed_dt = fixed_dt;
        if (accumulator_ >= fixed_dt && stats_.fixed_steps < max_steps) {
          accumulator_ -= fixed_dt;
          ++stats_.fixed_steps;
          return true;
        }
        if (stats_.fixed_steps >= max_steps) {
          // Spiral-of-death guard: discard excess backlog
          accumulator_ = 0.0f;
        }
        stats_.alpha = (fixed_dt > 0.0f) ? (accumulator_ / fixed_dt) : 0.0f;
        return false;
    }

    FrameStats stats() const override {
      return stats_;
    }
  };

  FrameTimer& FrameTimer::init(uint32_t period_ms) {
    static FrameTimerImpl instance(period_ms);
    return instance;
  }

  FramePacer& FramePacer::init(uint32_t target_fps, float max_dt) {
    static FramePacerImpl instance(target_fps, max_dt);
    return instance;
  }


} // namespace core
