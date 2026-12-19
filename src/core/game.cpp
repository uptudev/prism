module;
#include <cstdint>
#include <utility>

export module game;
import aliases;
import clock;
import rng;

export namespace core {

  /**
   * Non-templated frame execution & synchronization runner interface.
   */
  struct GameRunner {
    using Callback = void(*)(void*, float);
    using FlushCallback = void(*)(void*);

    GameRunner() = default;
    GameRunner(const GameRunner&) = delete;
    GameRunner& operator=(const GameRunner&) = delete;
    virtual ~GameRunner() = default;

    /** Returns the process-wide singleton runner instance. */
    static GameRunner& init();

    virtual void step_frame(void* world_ctx, Callback fixed, float fixed_dt, FlushCallback flush, Callback par, Callback sync) = 0;
    virtual usize thread_count() const = 0;
    virtual FrameStats stats() const = 0;
  };

  template <typename WorldType>
  struct Game {
    using StepFn = void(*)(WorldType&, float);

    Game() = default;
    Game(Game&&) noexcept = default;
    Game& operator=(Game&&) = delete;
    Game(const Game&) = delete;
    Game& operator=(const Game&) = delete;
    ~Game() = default;

    static Game create() { return Game{}; }
    Game with_par(StepFn par);
    Game with_sync(StepFn sync);
    Game with_fixed(StepFn fixed, float fixed_hz = 120.0f);
    Game with_seed(uint64_t seed);

    WorldType& world() { return world_; }
    void step(usize frames = 1);
    usize thread_count() const { return runner_.thread_count(); }
    FrameStats stats() const { return runner_.stats(); }

  private:
    StepFn run_fixed_ = nullptr;
    float fixed_dt_ = 1.0f / 120.0f;
    StepFn run_par_ = nullptr;
    StepFn run_sync_ = nullptr;
    WorldType world_ = WorldType::create();
    GameRunner& runner_ = GameRunner::init();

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
  Game<WorldType> Game<WorldType>::with_par(StepFn par) {
    run_par_ = par;
    return std::move(*this);
  }

  template <typename WorldType>
  Game<WorldType> Game<WorldType>::with_sync(StepFn sync) {
    run_sync_ = sync;
    return std::move(*this);
  }

  template <typename WorldType>
  Game<WorldType> Game<WorldType>::with_fixed(StepFn fixed, float fixed_hz) {
    run_fixed_ = fixed;
    fixed_dt_ = 1.0f / fixed_hz;
    return std::move(*this);
  }

  template <typename WorldType>
  Game<WorldType> Game<WorldType>::with_seed(uint64_t seed) {
    world_.template insert_resource<WorkerRngPool>(seed);
    return std::move(*this);
  }

  template <typename WorldType>
  void Game<WorldType>::step(usize frames) {
    StepContext ctx{&world_, run_fixed_, run_par_, run_sync_};
    const auto fixed_cb = run_fixed_ ? &invoke_fixed : nullptr;
    const auto par_cb = run_par_ ? &invoke_par : nullptr;
    const auto sync_cb = run_sync_ ? &invoke_sync : nullptr;

    while (frames--) {
      runner_.step_frame(&ctx, fixed_cb, fixed_dt_, &invoke_flush, par_cb, sync_cb);
    }
  }

} // export namespace core
