module;
#include <cstdint>

#include <EASTL/unique_ptr.h>
#include <EASTL/utility.h>

/**
 * High-level `Game` fluent builder and NVI `GameRunner` execution loop.
 */
export module game;
import aliases;
import clock;
import rng;
import thread_pool;

export namespace core {

  /**
   * Non-templated NVI frame execution & synchronization runner interface.
   */
  class GameRunner {
  public:
    using Callback = void (*)(void*, float);
    using FlushCallback = void (*)(void*);

    GameRunner() = default;
    GameRunner(const GameRunner&) = delete;
    GameRunner& operator=(const GameRunner&) = delete;
    virtual ~GameRunner() = default;

    /// Creates an owned runner managing timer, frame pacer, and thread pool.
    [[nodiscard]] static eastl::unique_ptr<GameRunner> create(
      uint32_t target_fps = 120,
      float max_dt = 0.12f,
      uint32_t timer_period_ms = 1
    );

    /// Advances the simulation by one frame across fixed, par, and sync stages.
    void step_frame(
      void* world_ctx,
      Callback fixed,
      float fixed_dt,
      FlushCallback flush,
      Callback par,
      Callback sync
    ) {
      do_step_frame(world_ctx, fixed, fixed_dt, flush, par, sync);
    }

    /// Returns the number of worker threads managed by the runner.
    [[nodiscard]] usize thread_count() const noexcept {
      return do_thread_count();
    }

    /// Returns the latest frame timing statistics.
    [[nodiscard]] FrameStats stats() const noexcept {
      return do_stats();
    }

    /// Returns a reference to the runner-owned worker thread pool.
    [[nodiscard]] ThreadPool& thread_pool() noexcept {
      return do_thread_pool();
    }

  private:
    virtual void do_step_frame(
      void* world_ctx,
      Callback fixed,
      float fixed_dt,
      FlushCallback flush,
      Callback par,
      Callback sync
    ) = 0;
    virtual usize do_thread_count() const noexcept = 0;
    virtual FrameStats do_stats() const noexcept = 0;
    virtual ThreadPool& do_thread_pool() noexcept = 0;
  };

  /// Fluent builder and execution driver binding a `WorldType` to `GameRunner`.
  template <typename WorldType>
  class Game {
  public:
    using StepFn = void (*)(WorldType&, float);

    Game() = default;
    Game(Game&&) noexcept = default;
    Game& operator=(Game&&) = delete;
    Game(const Game&) = delete;
    Game& operator=(const Game&) = delete;
    ~Game() = default;

    /// Constructs a new `Game` instance with a default world and runner.
    [[nodiscard]] static Game create(
      uint32_t target_fps = 120,
      float max_dt = 0.12f,
      uint32_t timer_period_ms = 1
    ) {
      return Game(target_fps, max_dt, timer_period_ms);
    }

    /// Registers the parallel per-frame update callback.
    [[nodiscard]] Game&& with_par(StepFn par) && noexcept;

    /// Registers the main-thread synchronous per-frame update callback.
    [[nodiscard]] Game&& with_sync(StepFn sync) && noexcept;

    /// Registers the fixed-timestep update callback and target tick rate.
    [[nodiscard]] Game&& with_fixed(
      StepFn fixed,
      float fixed_hz = 120.0f
    ) && noexcept;

    /// Seeds and inserts the per-worker deterministic RNG pool resource.
    [[nodiscard]] Game&& with_seed(uint64_t seed) &&;

    /// Returns mutable access to the underlying ECS world.
    [[nodiscard]] WorldType& world() noexcept { return world_; }

    /// Runs `frames` iterations of the configured game loop.
    void step(usize frames = 1);

    /// Returns the number of worker threads in the runner's pool.
    [[nodiscard]] usize thread_count() const noexcept {
      return runner_->thread_count();
    }

    /// Returns the latest frame timing statistics.
    [[nodiscard]] FrameStats stats() const noexcept {
      return runner_->stats();
    }

    /// Returns a reference to the runner's worker thread pool.
    [[nodiscard]] ThreadPool& thread_pool() noexcept {
      return runner_->thread_pool();
    }

  private:
    Game(uint32_t target_fps, float max_dt, uint32_t timer_period_ms)
      : runner_(GameRunner::create(target_fps, max_dt, timer_period_ms)),
        world_(WorldType::create(runner_->thread_count())) {
      world_.set_thread_pool(&runner_->thread_pool());
    }

    StepFn run_fixed_ = nullptr;
    float fixed_dt_ = 1.0f / 120.0f;
    StepFn run_par_ = nullptr;
    StepFn run_sync_ = nullptr;
    eastl::unique_ptr<GameRunner> runner_;
    WorldType world_;

    struct StepContext {
      WorldType* world;
      StepFn fixed;
      StepFn par;
      StepFn sync;
    };

    static void invoke_fixed(void* raw, float dt) {
      auto* ctx = static_cast<StepContext*>(raw);
      ctx->fixed(*ctx->world, dt);
    }

    static void invoke_par(void* raw, float dt) {
      auto* ctx = static_cast<StepContext*>(raw);
      ctx->par(*ctx->world, dt);
    }

    static void invoke_sync(void* raw, float dt) {
      auto* ctx = static_cast<StepContext*>(raw);
      ctx->sync(*ctx->world, dt);
    }

    static void invoke_flush(void* raw) {
      static_cast<StepContext*>(raw)->world->flush();
    }
  };

  template <typename WorldType>
  Game<WorldType>&& Game<WorldType>::with_par(StepFn par) && noexcept {
    run_par_ = par;
    return eastl::move(*this);
  }

  template <typename WorldType>
  Game<WorldType>&& Game<WorldType>::with_sync(StepFn sync) && noexcept {
    run_sync_ = sync;
    return eastl::move(*this);
  }

  template <typename WorldType>
  Game<WorldType>&& Game<WorldType>::with_fixed(
    StepFn fixed,
    float fixed_hz
  ) && noexcept {
    run_fixed_ = fixed;
    fixed_dt_ = 1.0f / fixed_hz;
    return eastl::move(*this);
  }

  template <typename WorldType>
  Game<WorldType>&& Game<WorldType>::with_seed(uint64_t seed) && {
    world_.template insert_resource<WorkerRngPool>(runner_->thread_count(), seed);
    return eastl::move(*this);
  }

  template <typename WorldType>
  void Game<WorldType>::step(usize frames) {
    StepContext ctx{&world_, run_fixed_, run_par_, run_sync_};
    const auto fixed_cb = run_fixed_ ? &invoke_fixed : nullptr;
    const auto par_cb = run_par_ ? &invoke_par : nullptr;
    const auto sync_cb = run_sync_ ? &invoke_sync : nullptr;

    while (frames--) {
      runner_->step_frame(
        &ctx,
        fixed_cb,
        fixed_dt_,
        &invoke_flush,
        par_cb,
        sync_cb
      );
    }
  }

} // export namespace core
