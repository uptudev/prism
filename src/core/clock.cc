module;
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <thread>

#if defined(_MSC_VER)
  #include <intrin.h>
#endif

#if defined(_WIN32)
  #define NOMINMAX
  #include <windows.h>
  #include <timeapi.h>
  #pragma comment(lib, "winmm.lib")
#endif

module clock;

namespace {
  inline void cpu_pause() {
#if defined(_MSC_VER)
    _mm_pause();
#elif defined(__x86_64__) || defined(_M_X64)
    __asm__ __volatile__("pause" ::: "memory");
#else
    std::this_thread::yield();
#endif
  }
} // namespace

namespace core {

  ScopedHighResTimer::ScopedHighResTimer(uint32_t period_ms) : period_ms_(period_ms) {
#if defined(_WIN32)
    timeBeginPeriod(period_ms_);
#endif
  }

  ScopedHighResTimer::~ScopedHighResTimer() {
#if defined(_WIN32)
    timeEndPeriod(period_ms_);
#endif
  }

  FramePacer::FramePacer(uint32_t target_fps, float max_dt)
    : target_frame_time_(std::chrono::nanoseconds(1'000'000'000 / target_fps)),
      max_dt_(max_dt),
      last_frame_time_(Clock::now()),
      next_frame_time_(last_frame_time_) {}

  float FramePacer::begin_frame() {
    auto now = Clock::now();
    float dt = std::chrono::duration<float>(now - last_frame_time_).count();
    last_frame_time_ = now;

    if (first_frame_) {
      dt = std::chrono::duration<float>(target_frame_time_).count();
      first_frame_ = false;
    }

    dt = std::min(dt, max_dt_);
    next_frame_time_ += target_frame_time_;
    return dt;
  }

  void FramePacer::end_frame() {
    auto now = Clock::now();
    if (now < next_frame_time_) {
      auto remaining = next_frame_time_ - now;
      if (remaining > std::chrono::microseconds(200)) {
        std::this_thread::sleep_for(remaining - std::chrono::microseconds(200));
      }
      while (Clock::now() < next_frame_time_) {
        cpu_pause();
      }
    } else {
      next_frame_time_ = now;
    }
  }

} // namespace core
