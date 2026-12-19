module;
#include <atomic>

module game;
import aliases;
import clock;
import thread_pool;

namespace core {

  /** Concrete `GameRunner` orchestrating frame pacing, worker dispatch, and sync barriers. */
  class GameRunnerImpl final : public GameRunner {
    FrameTimer& os_timer_ = FrameTimer::init();
    FramePacer& pacer_ = FramePacer::init();
    ThreadPool& pool_ = ThreadPool::init();
    std::atomic_bool frame_complete_{false};

  public:
    GameRunnerImpl() = default;
    ~GameRunnerImpl() override = default;

    void step_frame(void* world_ctx, Callback fixed, float fixed_dt, FlushCallback flush, Callback par, Callback sync) override {
      float dt = pacer_.begin_frame();

      if (fixed) {
        while (pacer_.pop_fixed_step(fixed_dt)) {
          frame_complete_.store(false, mem_rel);
          pool_.run([this, world_ctx, fixed, fixed_dt]() {
            fixed(world_ctx, fixed_dt);
            frame_complete_.store(true, mem_rel);
            frame_complete_.notify_one();
          });
          frame_complete_.wait(false, mem_acq);
          if (flush) flush(world_ctx);
        }
      }

      if (par) {
        frame_complete_.store(false, mem_rel);
        pool_.run([this, world_ctx, par, dt]() {
          par(world_ctx, dt);
          frame_complete_.store(true, mem_rel);
          frame_complete_.notify_one();
        });
        frame_complete_.wait(false, mem_acq);
      }

      if (sync) sync(world_ctx, dt);
      if (flush) flush(world_ctx);
      pacer_.end_frame();
    }
    usize thread_count() const override { return pool_.thread_count(); }
    FrameStats stats() const override { return pacer_.stats(); }
  };

  GameRunner& GameRunner::init() {
    static GameRunnerImpl instance;
    return instance;
  }

} // namespace core
