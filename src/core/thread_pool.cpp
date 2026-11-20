module;
#include <cstddef>
#include <memory>
#include <utility>

/**
 * Work-stealing thread pool and per-worker Chase-Lev job queues.
 */
export module thread_pool;
import aliases;

export namespace core {
  constexpr usize kMaxJobs = 4096;
  constexpr usize kMaxThreads = 127;

  /**
   * Type-erased callable stored directly inside lock-free ring buffers.
   */
  class Job {
  public:
    using TaskFn = void(*)(void*);
    constexpr Job() = default;
    constexpr Job(TaskFn fn, void* payload) : fn_(fn), payload_(payload) {}
    void execute() const { if (fn_) fn_(payload_); }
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
  bool try_push_local_job(JobQueue* queue, Job job);

  /**
   * Pops the most recent job (LIFO) from `queue`, or `None` if empty.
   */
  Option<Job> try_pop_local_job(JobQueue* queue);

  /**
   * Wakes sleeping workers on the current thread's pool. No-op off-pool.
   */
  void notify_workers();

  /**
   * Fixed-size work-stealing thread pool.
   *
   * External threads submit work via `run()`; workers fork sub-tasks into
   * `tls_local_queue` and steal from peers when idle.
   */
  class ThreadPool {
  public:
    struct Impl;
    ThreadPool() noexcept;
    ~ThreadPool();
    ThreadPool(ThreadPool&&) noexcept;
    ThreadPool& operator=(ThreadPool&&) noexcept;
    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    /**
     * Spawns `hardware_concurrency() - 1` workers (clamped to `[1, kMaxThreads]`),
     * leaving one core for the main thread.
     */
    static ThreadPool init();
    usize thread_count() const;

    /**
     * Queues a callable onto the external submission queue.
     */
    template <typename Fn>
    void run(Fn &&fn) {
      if (!impl_) return;
      struct TaskPayload { Fn fn; };
      auto* payload = static_cast<TaskPayload*>(::operator new(sizeof(TaskPayload)));
      new (payload) TaskPayload{std::forward<Fn>(fn)};

      auto task_bridge = [](void *raw) {
        auto *ptr = static_cast<TaskPayload*>(raw);
        ptr->fn();
        ptr->~TaskPayload();
        ::operator delete(ptr);
      };
      enqueue_job(Job(task_bridge, payload));
    }

  private:
    std::unique_ptr<Impl> impl_ = nullptr;
    void enqueue_job(Job job);
    static void worker_loop(usize thread_id, Impl* impl);
  };
} // namespace core
