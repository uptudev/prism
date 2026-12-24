module;
#include <chrono>
#include <cstdint>
#include <thread>

#include <EASTL/algorithm.h>
#include <EASTL/unique_ptr.h>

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

  /// Concrete `FrameTimer` managing `timeBeginPeriod` / `timeEndPeriod`.
  class FrameTimerImpl final : public FrameTimer {
    uint32_t period_ms_;

  public:
    explicit FrameTimerImpl(uint32_t period_ms) noexcept
      : period_ms_(period_ms) {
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

  /// Concrete `FramePacer` backed by `std::chrono::steady_clock`.
  class FramePacerImpl final : public FramePacer {
    Clock::duration target_frame_time_;
    float max_dt_;
    float accumulator_ = 0.0f;
    Clock::time_point last_frame_time_;
    Clock::time_point next_frame_time_;
    bool first_frame_ = true;
    FrameStats stats_{};

  public:
    explicit FramePacerImpl(uint32_t target_fps, float max_dt) noexcept
      : target_frame_time_(std::chrono::nanoseconds(1'000'000'000 / target_fps)),
        max_dt_(max_dt),
        last_frame_time_(Clock::now()),
        next_frame_time_(last_frame_time_) {}

  private:
    float do_begin_frame() override {
      auto now = Clock::now();
      float dt = std::chrono::duration<float>(now - last_frame_time_).count();
      last_frame_time_ = now;

      // Avoid a giant dt spike from startup/init overhead before frame 0
      if (first_frame_) {
        dt = std::chrono::duration<float>(target_frame_time_).count();
        first_frame_ = false;
      }

      stats_.total_ms = dt * 1000.0f;
      stats_.fps = (dt > 0.0f) ? (1.0f / dt) : 0.0f;
      stats_.fixed_steps = 0;

      dt = eastl::min(dt, max_dt_);
      accumulator_ += dt;
      next_frame_time_ += target_frame_time_;
      return dt;
    }

    void do_end_frame() override {
      auto now = Clock::now();
      stats_.work_ms =
        std::chrono::duration<float, std::milli>(now - last_frame_time_).count();
      if (now < next_frame_time_) {
        auto remaining = next_frame_time_ - now;
        // Yield to OS until 200us before deadline, then busy-spin the tail
        if (remaining > std::chrono::microseconds(200)) {
          std::this_thread::sleep_for(remaining - std::chrono::microseconds(200));
        }
        while (Clock::now() < next_frame_time_) {
          cpu_pause();
        }
      } else if (now - next_frame_time_ > target_frame_time_) {
        // Fell behind by more than a full frame; reset target phase
        next_frame_time_ = now;
      }
    }

    bool do_pop_fixed_step(
      float fixed_dt,
      uint32_t max_steps
    ) noexcept override {
      stats_.fixed_dt = fixed_dt;
      const float max_backlog = fixed_dt * static_cast<float>(max_steps);
      if (accumulator_ > max_backlog) {
        accumulator_ = max_backlog;
      }

      // Prevent jitter-induced skipped ticks when a fast frame follows a slow one
      if (
        stats_.fixed_steps == 0 &&
        accumulator_ < fixed_dt &&
        accumulator_ >= fixed_dt * 0.75f
      ) {
        accumulator_ = fixed_dt;
      }

      if (accumulator_ >= fixed_dt && stats_.fixed_steps < max_steps) {
        accumulator_ -= fixed_dt;
        ++stats_.fixed_steps;
        return true;
      }
      stats_.alpha = (fixed_dt > 0.0f) ? (accumulator_ / fixed_dt) : 0.0f;
      return false;
    }

    FrameStats do_stats() const noexcept override {
      return stats_;
    }
  };

  eastl::unique_ptr<FrameTimer> FrameTimer::create(uint32_t period_ms) {
    return eastl::make_unique<FrameTimerImpl>(period_ms);
  }

  eastl::unique_ptr<FramePacer> FramePacer::create(
    uint32_t target_fps,
    float max_dt
  ) {
    return eastl::make_unique<FramePacerImpl>(target_fps, max_dt);
  }

} // namespace core
