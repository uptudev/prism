module;
#include <cstddef>

#include <EASTL/type_traits.h>
#include <EASTL/unique_ptr.h>
#include <EASTL/utility.h>

/**
 * Work-stealing thread pool and per-worker Chase-Lev job queues.
 */
export module thread_pool;
import aliases;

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
    virtual usize do_thread_count() const noexcept = 0;
  };

} // export namespace core
