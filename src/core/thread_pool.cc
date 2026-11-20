module;
#include <atomic>
#include <cstddef>
#include <memory>
#include <mutex>
#include <ranges>
#include <thread>
#include <utility>

#include <EASTL/array.h>
#include <EASTL/deque.h>
#include <EASTL/fixed_vector.h>

module thread_pool;

namespace {
  inline thread_local core::ThreadPool::Impl* tls_pool_impl = nullptr;
} // namespace

namespace core {
  /**
   * Single-producer, multi-consumer Chase-Lev ring buffer.
   * Owner pushes/pops at `tail_` (LIFO); thieves steal from `head_` (FIFO).
   */
  class JobQueue {
  public:
    explicit JobQueue(usize power_of_two_capacity)
    : capacity_(power_of_two_capacity), mask_(power_of_two_capacity - 1) {}
    ~JobQueue() = default;
    JobQueue(const JobQueue&) = delete;
    JobQueue& operator=(const JobQueue&) = delete;

    bool empty() const;

    bool push(Job job);
    Option<Job> pop();
    Option<Job> steal();

  private:
    // pad to separate cache lines so thieves don't invalidate owner writes
    alignas(64) a_usize head_{0};
    alignas(64) a_usize tail_{0};
    eastl::array<std::atomic<Job>, kMaxJobs> vector_;
    usize capacity_;
    usize mask_;
  };

  class ThreadContext {
  public:
    static ThreadContext init(std::unique_ptr<JobQueue> queue) {
      return ThreadContext(std::move(queue));
    };
    constexpr ThreadContext() = default;
    JobQueue* get_queue() const { return jobs_.get(); }
  private:
    std::unique_ptr<JobQueue> jobs_ = nullptr;

    explicit ThreadContext(std::unique_ptr<JobQueue> queue)
      : jobs_(std::move(queue)) {}
  };

  bool JobQueue::empty() const {
    usize h = head_.load(mem_cst);
    usize t = tail_.load(mem_cst);
    return h >= t;
  }

  bool JobQueue::push(Job job) {
    usize h = head_.load(mem_acq);
    usize t = tail_.load(mem_rlx);
    if (t - h >= capacity_) {
      return false;
    }
    vector_[t & mask_].store(job, mem_rlx);
    tail_.store(t + 1, mem_cst);
    return true;
  }

  Option<Job> JobQueue::pop() {
    usize t = tail_.load(mem_rlx);
    if (t == 0)
      return None;
    t--;
    tail_.store(t, mem_rlx);

    std::atomic_thread_fence(mem_cst);
    usize h = head_.load(mem_rlx);
    if (h > t) {
      tail_.store(t + 1, mem_rlx);
      return None;
    }

    Option<Job> job = vector_[t & mask_].load(mem_rlx);

    // last item in queue: race thieves via CAS and reset `tail_` either way
    if (h == t) {
      if (!head_.compare_exchange_strong(h, h + 1, mem_cst, mem_rlx))
        job = None;
      tail_.store(t + 1, mem_rlx);
    }

    return job;
  }

  Option<Job> JobQueue::steal() {
    // skip the seq_cst fence when empty
    if (head_.load(mem_rlx) >= tail_.load(mem_rlx)) {
      return None;
    }

    usize h = head_.load(mem_acq);
    std::atomic_thread_fence(mem_cst);
    usize t = tail_.load(mem_acq);
    if (h >= t)
      return None;

    Option<Job> job = vector_[h & mask_].load(mem_rlx);
    if (!head_.compare_exchange_strong(h, h + 1, mem_cst, mem_rlx))
      job = None;
    return job;
  }

  struct ThreadPool::Impl {
    std::atomic_bool shutdown{false};
    eastl::fixed_vector<ThreadContext, kMaxThreads, false> context;
    eastl::fixed_vector<std::jthread, kMaxThreads, false> threads;

    std::mutex external_mutex;
    eastl::deque<Job> external_jobs;
    a_usize external_count{0};

    std::atomic<uint32_t> job_signal{0};
    std::atomic<uint32_t> sleeping_workers{0};
  };

  void notify_workers() {
    if (!tls_pool_impl) return;
    tls_pool_impl->job_signal.fetch_add(1, mem_rel);
    tls_pool_impl->job_signal.notify_all();
  }

  bool try_push_local_job(JobQueue* queue, Job job) {
    return queue ? queue->push(job) : false;
  }

  Option<Job> try_pop_local_job(JobQueue* queue) {
    return queue ? queue->pop() : None;
  }

  ThreadPool::ThreadPool() noexcept = default;
  ThreadPool::ThreadPool(ThreadPool&&) noexcept = default;
  ThreadPool& ThreadPool::operator=(ThreadPool&&) noexcept = default;
  ThreadPool::~ThreadPool() {
    if (!impl_) return;
    impl_->shutdown.store(true, mem_rel);
    impl_->job_signal.fetch_add(1, mem_rel);
    impl_->job_signal.notify_all();
    impl_->threads.clear();
  }

  ThreadPool ThreadPool::init() {
    ThreadPool tp;
    tp.impl_ = std::make_unique<ThreadPool::Impl>();

    usize cores = std::thread::hardware_concurrency();
    usize threads = (cores > 1) ? (cores - 1) : 1;
    if (threads > kMaxThreads) threads = kMaxThreads;

    for (usize i : std::views::iota(usize{0}, threads)) {
      auto queue = std::make_unique<JobQueue>(kMaxJobs);
      tp.impl_->context.push_back(ThreadContext::init(std::move(queue)));
    }

    Impl* raw_impl = tp.impl_.get();
    for (usize i : std::views::iota(usize{0}, threads)) {
      tp.impl_->threads.push_back(std::jthread([raw_impl, i]() {
        worker_loop(i, raw_impl);
      }));
    }
    return tp;
  }

  void ThreadPool::worker_loop(usize thread_id, ThreadPool::Impl* impl) {
    auto& queue = *impl->context[thread_id].get_queue();
    tls_local_queue = &queue;
    tls_pool_impl = impl;
    tls_worker_index = thread_id;

    while (!impl->shutdown.load(mem_acq)) {
      if (auto job = queue.pop()) {
        job->execute();
        continue;
      }

      if (impl->external_count.load(mem_acq) > 0) {
        Job ext_job;
        bool has_ext = false;
        {
          std::lock_guard<std::mutex> lock(impl->external_mutex);
          if (!impl->external_jobs.empty()) {
            ext_job = impl->external_jobs.front();
            impl->external_jobs.pop_front();
            impl->external_count.fetch_sub(1, mem_rlx);
            has_ext = true;
          }
        }
        if (has_ext) {
          ext_job.execute();
          continue;
        }
      }

      bool stole_work = false;
      for (usize i = 0; i < impl->context.size(); ++i) {
        if (i == thread_id) continue;
        if (auto target_queue = impl->context[i].get_queue()) {
          if (auto job = target_queue->steal()) {
            job->execute();
            stole_work = true;
            break;
          }
        }
      }

      /*
       * Increment `sleeping_workers` and snapshot `job_signal` before the final
       * queue sweep so concurrent pushes either bump the signal after our snapshot
       * or show up during the sweep (prevents missed wakeups).
       */
      if (!stole_work) {
        impl->sleeping_workers.fetch_add(1, mem_cst);
        uint32_t current_signal = impl->job_signal.load(mem_cst);
        bool has_work = (impl->external_count.load(mem_cst) > 0);
        if (!has_work) {
          for (usize i = 0; i < impl->context.size(); ++i) {
            if (auto target_queue = impl->context[i].get_queue()) {
              if (!target_queue->empty()) {
                has_work = true;
                break;
              }
            }
          }
        }
        if (!has_work && !impl->shutdown.load(mem_acq)) {
          impl->job_signal.wait(current_signal, mem_acq);
        }
        impl->sleeping_workers.fetch_sub(1, mem_rlx);
      }
    }

    tls_worker_index = 0;
    tls_pool_impl = nullptr;
    tls_local_queue = nullptr;
  }

  void ThreadPool::enqueue_job(Job job) {
    if (!impl_ || impl_->context.empty()) return;
    {
      std::lock_guard<std::mutex> lock(impl_->external_mutex);
      impl_->external_jobs.push_back(job);
      impl_->external_count.fetch_add(1, mem_cst);
    }
    if (impl_->sleeping_workers.load(mem_cst) > 0) {
      impl_->job_signal.fetch_add(1, mem_rel);
      impl_->job_signal.notify_one();
    }
  }

  usize ThreadPool::thread_count() const {
    if (!impl_) return 0;
    return impl_->threads.size();
  }
} // namespace core
