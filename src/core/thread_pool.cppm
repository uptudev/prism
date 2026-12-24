module;
#include <cstddef>

#include <EASTL/span.h>
#include <EASTL/type_traits.h>
#include <EASTL/unique_ptr.h>
#include <EASTL/utility.h>

/**
 * Work-stealing thread pool and per-worker Chase-Lev job queues.
 */
export module thread_pool;
import aliases;
import clock;

export namespace core {

  /// Maximum number of pending tasks per worker Chase-Lev ring buffer.
  constexpr usize MAX_JOBS = 4096;

  /// Maximum number of worker threads spawned by `ThreadPool`.
  constexpr usize MAX_THREADS = 127;

  /// Type-erased callable stored directly inside lock-free ring buffers.
  class Job {
  public:
    using TaskFn = void (*)(void*);

    constexpr Job() noexcept = default;
    constexpr Job(TaskFn fn, void* payload) noexcept
      : fn_(fn), payload_(payload) {}

    /// Invokes the stored task callback with its payload pointer.
    void execute() const {
      if (fn_) fn_(payload_);
    }

  private:
    TaskFn fn_ = nullptr;
    void* payload_ = nullptr;
  };

  class JobQueue;
  inline thread_local JobQueue* tls_local_queue = nullptr;
  inline thread_local usize tls_worker_index = 0;

  /**
   * Pushes a job onto the calling worker's local queue.
   * Returns `false` if `queue` is null or full (caller should run inline).
   */
  [[nodiscard]] bool try_push_local_job(JobQueue* queue, Job job) noexcept;

  /// Pops the most recent job (LIFO) from `queue`, or `NONE` if empty.
  [[nodiscard]] Option<Job> try_pop_local_job(JobQueue* queue) noexcept;

  /// Wakes sleeping workers on the current thread's pool. No-op off-pool.
  void notify_workers() noexcept;

  /**
   * Fixed-size work-stealing NVI thread pool interface.
   *
   * External threads submit work via `run()`; workers fork sub-tasks into
   * `tls_local_queue` and steal from peers when idle.
   */
  class ThreadPool {
  public:
    ThreadPool() = default;
    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;
    virtual ~ThreadPool() = default;

    /**
     * Creates an owned thread pool instance, spawning
     * `hardware_concurrency() - 1` workers (clamped to `[1, MAX_THREADS]`).
     */
    [[nodiscard]] static eastl::unique_ptr<ThreadPool> create();

    /// Submits a pre-built type-erased `Job` to the external queue.
    void submit(Job job) {
      do_enqueue_job(job);
    }


    /// Submits a batch of pre-built `Job`s under a single lock and wakes all workers.
    void submit_batch(eastl::span<const Job> jobs) {
      if (!jobs.empty()) {
        do_enqueue_batch(jobs);
      }
    }

    /// Pops one job from the external queue so the main thread can help drain work.
    [[nodiscard]] Option<Job> try_pop_external() noexcept {
      return do_try_pop_external();
    }

    /// Returns the number of active worker threads in the pool.
    [[nodiscard]] usize thread_count() const noexcept {
      return do_thread_count();
    }

    /// Queues an arbitrary callable onto the external submission queue.
    template <typename Fn>
    void run(Fn&& fn) {
      using DecayedFn = eastl::decay_t<Fn>;
      struct TaskPayload {
        DecayedFn fn;
      };
      auto* payload =
        static_cast<TaskPayload*>(::operator new(sizeof(TaskPayload)));
      new (payload) TaskPayload{eastl::forward<Fn>(fn)};

      auto task_bridge = [](void* raw) {
        auto* ptr = static_cast<TaskPayload*>(raw);
        ptr->fn();
        ptr->~TaskPayload();
        ::operator delete(ptr);
      };
      do_enqueue_job(Job(task_bridge, payload));
    }

  private:
    virtual void do_enqueue_job(Job job) = 0;
    virtual void do_enqueue_batch(eastl::span<const Job> jobs) = 0;
    virtual Option<Job> do_try_pop_external() noexcept = 0;
    virtual usize do_thread_count() const noexcept = 0;
  };

  /// Pushes `jobs` onto `tls_local_queue` (on workers) or `pool` (on main).
  inline void dispatch_jobs(
    ThreadPool* pool,
    eastl::span<const Job> jobs
  ) {
    if (jobs.empty()) return;
    if (tls_local_queue) {
      for (const Job& job : jobs) {
        if (!try_push_local_job(tls_local_queue, job)) [[unlikely]] {
          job.execute();
        }
      }
      notify_workers();
    } else if (pool) {
      pool->submit_batch(jobs);
    } else {
      for (const Job& job : jobs) {
        job.execute();
      }
    }
  }

  /// Helps drain local or external jobs on the calling thread until `pending == 0`.
  inline void wait_for_jobs(
    ThreadPool* pool,
    a_usize& pending
  ) noexcept {
    while (pending.load(MEM_ACQ) > 0) {
      if (tls_local_queue) {
        if (auto job = try_pop_local_job(tls_local_queue)) {
          job->execute();
          continue;
        }
      } else if (pool) {
        if (auto job = pool->try_pop_external()) {
          job->execute();
          continue;
        }
      }
      cpu_pause();
    }
  }

} // export namespace core
