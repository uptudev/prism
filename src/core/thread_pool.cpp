module;
#include <cstddef>
#include <memory>
#include <utility>

export module thread_pool;
import aliases;

export namespace core {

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

  bool try_push_local_job(JobQueue* queue, Job job);
  Option<Job> try_pop_local_job(JobQueue* queue);

  class ThreadPool {
  private:
    struct Impl;
    std::shared_ptr<Impl> impl_ = nullptr;
    void enqueue_job(Job job);
    static void worker_loop(usize thread_id, std::shared_ptr<Impl> impl);

  public:
    constexpr ThreadPool() = default;
    ~ThreadPool();
    static ThreadPool init();
    usize thread_count() const;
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
  };
} // namespace core
