module;
#include <atomic>
#include <cstdint>

#include <EASTL/unique_ptr.h>
#include <tracy/Tracy.hpp>

module game;
import aliases;
import clock;
import thread_pool;

namespace core {

  /**
   * Concrete `GameRunner` orchestrating frame pacing, worker dispatch, and
   * synchronization barriers.
   */
  class GameRunnerImpl final : public GameRunner {
    eastl::unique_ptr<FrameTimer> os_timer_;
    eastl::unique_ptr<FramePacer> pacer_;
    eastl::unique_ptr<ThreadPool> pool_;
    std::atomic_bool frame_complete_{false};

  public:
    GameRunnerImpl(
      uint32_t target_fps,
      float max_dt,
      uint32_t timer_period_ms
    ) : os_timer_(FrameTimer::create(timer_period_ms)),
        pacer_(FramePacer::create(target_fps, max_dt)),
        pool_(ThreadPool::create()) {}

    ~GameRunnerImpl() override = default;

  private:
    void do_step_frame(
      void* world_ctx,
      Callback fixed,
      float fixed_dt,
      FlushCallback flush,
      Callback par,
      Callback sync
    ) override {
      float dt = pacer_->begin_frame();

      if (fixed) {
        ZoneScopedN("FixedStepLoop");
        while (pacer_->pop_fixed_step(fixed_dt)) {
          ZoneScopedN("FixedSubstep");
          frame_complete_.store(false, MEM_REL);
          pool_->run([this, world_ctx, fixed, fixed_dt]() {
            ZoneScopedN("Worker::FixedStep");
            fixed(world_ctx, fixed_dt);
            frame_complete_.store(true, MEM_REL);
            frame_complete_.notify_one();
          });
          frame_complete_.wait(false, MEM_ACQ);
          if (flush) flush(world_ctx);
        }
      }

      if (par) {
        ZoneScopedN("ParStep");
        frame_complete_.store(false, MEM_REL);
        pool_->run([this, world_ctx, par, dt]() {
          ZoneScopedN("Worker::ParStep");
          par(world_ctx, dt);
          frame_complete_.store(true, MEM_REL);
          frame_complete_.notify_one();
        });
        frame_complete_.wait(false, MEM_ACQ);
      }

      if (sync) {
        ZoneScopedN("SyncStep");
        sync(world_ctx, dt);
      }
      if (flush) flush(world_ctx);
      {
        ZoneScopedN("FramePacer::end_frame");
        pacer_->end_frame();
      }
      FrameMark;
    }

    usize do_thread_count() const noexcept override {
      return pool_->thread_count();
    }

    FrameStats do_stats() const noexcept override {
      return pacer_->stats();
    }

    ThreadPool& do_thread_pool() noexcept override {
      return *pool_;
    }
  };

  eastl::unique_ptr<GameRunner> GameRunner::create(
    uint32_t target_fps,
    float max_dt,
    uint32_t timer_period_ms
  ) {
    return eastl::make_unique<GameRunnerImpl>(
      target_fps,
      max_dt,
      timer_period_ms
    );
  }

} // namespace core
