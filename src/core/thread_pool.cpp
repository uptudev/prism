module;
#include <atomic>
#include <tracy/Tracy.hpp>
#include <cstddef>
#include <cstdio>
#include <memory>
#include <mutex>
#include <ranges>
#include <thread>
#include <utility>

#include <EASTL/array.h>
#include <EASTL/deque.h>
#include <EASTL/fixed_vector.h>

module thread_pool;
import aliases;

namespace core {

  class ThreadPoolImpl;

  namespace {
    inline thread_local ThreadPoolImpl* tls_pool_impl = nullptr;
  } // namespace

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

    bool empty() const {
      usize h = head_.load(mem_acq);
      usize t = tail_.load(mem_acq);
      return h >= t;
    }

    bool push(Job job) {
      usize h = head_.load(mem_acq);
      usize t = tail_.load(mem_rlx);
      if (t - h >= capacity_) {
        return false;
      }
      vector_[t & mask_].store(job, mem_rlx);
      tail_.store(t + 1, mem_cst);
      return true;
    }

    Option<Job> pop() {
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

    Option<Job> steal() {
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
    }
    constexpr ThreadContext() = default;
    JobQueue* get_queue() const { return jobs_.get(); }

  private:
    std::unique_ptr<JobQueue> jobs_ = nullptr;

    explicit ThreadContext(std::unique_ptr<JobQueue> queue)
      : jobs_(std::move(queue)) {}
  };

  /** Concrete `ThreadPool` owning worker threads and Chase-Lev queues. */
  class ThreadPoolImpl final : public ThreadPool {
  public:
    std::atomic_bool shutdown{false};
    eastl::fixed_vector<ThreadContext, kMaxThreads, false> context;
    eastl::fixed_vector<std::jthread, kMaxThreads, false> threads;

    std::mutex external_mutex;
    eastl::deque<Job> external_jobs;
    a_usize external_count{0};

    std::atomic<uint32_t> job_signal{0};
    std::atomic<uint32_t> sleeping_workers{0};

    ThreadPoolImpl() {
      usize cores = std::thread::hardware_concurrency();
      usize num_threads = (cores > 1) ? (cores - 1) : 1;
      if (num_threads > kMaxThreads) num_threads = kMaxThreads;

      for (usize i : std::views::iota(usize{0}, num_threads)) {
        auto queue = std::make_unique<JobQueue>(kMaxJobs);
        context.push_back(ThreadContext::init(std::move(queue)));
      }

      for (usize i : std::views::iota(usize{0}, num_threads)) {
        threads.push_back(std::jthread([this, i]() {
          worker_loop(i);
        }));
      }
    }

    ~ThreadPoolImpl() override {
      shutdown.store(true, mem_rel);
      job_signal.fetch_add(1, mem_rel);
      job_signal.notify_all();
      threads.clear();
    }

    usize thread_count() const override {
      return threads.size();
    }

  protected:
    void enqueue_job(Job job) override {
      if (context.empty()) return;
      {
        std::lock_guard<std::mutex> lock(external_mutex);
        external_jobs.push_back(job);
        external_count.fetch_add(1, mem_cst);
      }
      if (sleeping_workers.load(mem_cst) > 0) {
        job_signal.fetch_add(1, mem_rel);
        job_signal.notify_one();
      }
    }

  private:
    void worker_loop(usize thread_id) {
      char thread_name[32];
      std::snprintf(thread_name, sizeof(thread_name), "Prism Worker %zu", thread_id);
      tracy::SetThreadName(thread_name);

      auto& queue = *context[thread_id].get_queue();
      tls_local_queue = &queue;
      tls_pool_impl = this;
      tls_worker_index = thread_id;

      while (!shutdown.load(mem_acq)) {
        if (auto job = queue.pop()) {
          job->execute();
          continue;
        }

        if (external_count.load(mem_acq) > 0) {
          Job ext_job;
          bool has_ext = false;
          {
            std::lock_guard<std::mutex> lock(external_mutex);
            if (!external_jobs.empty()) {
              ext_job = external_jobs.front();
              external_jobs.pop_front();
              external_count.fetch_sub(1, mem_rlx);
              has_ext = true;
            }
          }
          if (has_ext) {
            ext_job.execute();
            continue;
          }
        }

        bool stole_work = false;
        for (usize i = 0; i < context.size(); ++i) {
          if (i == thread_id) continue;
          if (auto target_queue = context[i].get_queue()) {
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
          sleeping_workers.fetch_add(1, mem_cst);
          uint32_t current_signal = job_signal.load(mem_cst);
          bool has_work = (external_count.load(mem_cst) > 0);
          if (!has_work) {
            for (usize i = 0; i < context.size(); ++i) {
              if (auto target_queue = context[i].get_queue()) {
                if (!target_queue->empty()) {
                  has_work = true;
                  break;
                }
              }
            }
          }
          if (!has_work && !shutdown.load(mem_acq)) {
            job_signal.wait(current_signal, mem_acq);
          }
          sleeping_workers.fetch_sub(1, mem_rlx);
        }
      }

      tls_worker_index = 0;
      tls_pool_impl = nullptr;
      tls_local_queue = nullptr;
    }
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

  ThreadPool& ThreadPool::init() {
    static ThreadPoolImpl instance;
    return instance;
  }

} // namespace core
