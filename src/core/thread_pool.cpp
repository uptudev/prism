module;
#include <atomic>
#include <memory>
#include <ranges>
#include <thread>

#include <eastl/array.h>
#include <eastl/fixed_vector.h>
#include <utility>

export module thread_pool;
import aliases;
namespace {
  static constexpr usize kMaxJobs = 1024;
  static constexpr usize kMaxThreads = 128;
} // namespace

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

  class JobQueue {
  public:
    explicit JobQueue(usize power_of_two_capacity)
    : capacity_(power_of_two_capacity), mask_(power_of_two_capacity - 1) {}
    ~JobQueue() = default;
    JobQueue(const JobQueue&) = delete;
    JobQueue& operator=(const JobQueue&) = delete;

    bool push(Job job);
    Option<Job> pop();
    Option<Job> steal();
  private:
    alignas(64) a_usize head_{0};
    alignas(64) a_usize tail_{0};
    eastl::array<std::atomic<Job>, kMaxJobs> vector_;
    usize capacity_;
    usize mask_;
  };

  class ThreadContext {
  public:
    static ThreadContext init(std::shared_ptr<JobQueue> queue) {
      return ThreadContext(std::move(queue));
    };
    constexpr ThreadContext() = default;
    std::shared_ptr<JobQueue> get_queue() const { return jobs_; }
    std::weak_ptr<JobQueue> get_queue_ref() const { return jobs_ref_; }
  private:
    std::shared_ptr<JobQueue> jobs_ = nullptr;
    std::weak_ptr<JobQueue> jobs_ref_;

    explicit ThreadContext(std::shared_ptr<JobQueue> queue)
      : jobs_(std::move(queue)), jobs_ref_(jobs_) {}
  };

  export inline thread_local JobQueue* tls_local_queue = nullptr;

  class ThreadPool {
  private:
    struct Impl {
      std::atomic_bool shutdown{false};
      eastl::fixed_vector<ThreadContext, kMaxThreads, false> context;
      eastl::fixed_vector<std::jthread, kMaxThreads, false> threads;

      ~Impl() {
        shutdown.store(true, mem_rel);
      }
    };
    std::shared_ptr<Impl> impl_ = nullptr;

  public:
    constexpr ThreadPool() = default;
    static ThreadPool init();
    static void worker_loop(usize thread_id, std::shared_ptr<Impl> impl);
    template <typename Fn> void run(Fn &&fn) {
      if (!impl_ || impl_->context.empty()) return;
      struct TaskPayload {
        Fn fn;
      };

      auto* payload = static_cast<TaskPayload*>(::operator new(sizeof(TaskPayload)));
      new (payload) TaskPayload{std::forward<Fn>(fn)};

      auto task_bridge = [](void *raw) {
        auto *ptr = static_cast<TaskPayload *>(raw);
        ptr->fn();
        ptr->~TaskPayload();
        ::operator delete(ptr);
      };

      Job job(task_bridge, payload);
      impl_->context[0].get_queue()->push(job);
    }
  };

  bool JobQueue::push(Job job) {
    usize h = head_.load(mem_acq);
    usize t = tail_.load(mem_rlx);
    if (t - h >= capacity_) {
      return false;
    }
    vector_[t & mask_].store(job, mem_rlx);
    tail_.store(t + 1, mem_rel);
    return true;
  }

  Option<Job> JobQueue::pop() {
    usize t = tail_.load(mem_rlx);
    if (t == 0) return None;
    t--;
    tail_.store(t, mem_rlx);

    std::atomic_thread_fence(mem_cst);
    usize h = head_.load(mem_rlx);
    if (h > t) {
      tail_.store(t + 1, mem_rlx);
      return None;
    }

    Option<Job> job = vector_[t & mask_].load(mem_rlx);

    if (h == t) {
      if (!head_.compare_exchange_strong(h, h + 1, mem_cst, mem_rlx))
        job = None;
      tail_.store(t + 1, mem_rlx);
    }

    return job;
  }

  Option<Job> JobQueue::steal() {
    usize h = head_.load(mem_acq);
    std::atomic_thread_fence(mem_cst);
    usize t = tail_.load(mem_acq);
    if (h >= t) return None;

    Option<Job> job = vector_[h & mask_].load(mem_rlx);
    if (!head_.compare_exchange_strong(h, h + 1, mem_cst, mem_rlx))
      job = None;
    return job;
  }

  ThreadPool ThreadPool::init() {
    ThreadPool tp;
    tp.impl_ = std::make_shared<ThreadPool::Impl>();

    usize cores = std::thread::hardware_concurrency();
    usize threads = (cores > 1) ? (cores - 1) : 1;
    if (threads > kMaxThreads) threads = kMaxThreads;

    for (usize i : std::views::iota(usize{0}, threads)) {
      auto queue = std::make_shared<JobQueue>(kMaxJobs);
      tp.impl_->context.push_back(ThreadContext::init(std::move(queue)));
    }

    for (usize i : std::views::iota(usize{0}, threads)) {
      tp.impl_->threads.push_back(std::jthread([impl = tp.impl_, i]() {
        // 3. FIXED: Clean static call context invocation
        ThreadPool::worker_loop(i, impl);
      }));
    }
    return tp;
  }

  void ThreadPool::worker_loop(usize thread_id, std::shared_ptr<Impl> impl) {
    auto& queue = *impl->context[thread_id].get_queue();
    tls_local_queue = &queue;

    while (true) {
      if (impl->shutdown.load(mem_acq)) {
        break;
      }

      if (auto job = queue.pop()) {
        job->execute();
        continue;
      }

      bool stole_work = false;
      for (usize i = 0; i < impl->context.size(); ++i) {
        if (i == thread_id) continue;
        if (auto target_queue = impl->context[i].get_queue_ref().lock()) {
          if (auto job = target_queue->steal()) {
            job->execute();
            stole_work = true;
            break;
          }
        }
      }

      if (!stole_work) {
        std::this_thread::yield();
      }
    }

    tls_local_queue = nullptr;
  }

} // namespace core
