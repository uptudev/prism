module;
#include <atomic>
#include <cstddef>
#include <format>
#include <mutex>
#include <thread>

#include <EASTL/array.h>
#include <EASTL/deque.h>
#include <EASTL/fixed_vector.h>
#include <EASTL/span.h>
#include <EASTL/unique_ptr.h>
#include <EASTL/utility.h>
#include <tracy/Tracy.hpp>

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
    explicit JobQueue(usize power_of_two_capacity) noexcept
      : capacity_(power_of_two_capacity), mask_(power_of_two_capacity - 1) {}
    ~JobQueue() = default;
    JobQueue(const JobQueue&) = delete;
    JobQueue& operator=(const JobQueue&) = delete;

    [[nodiscard]] bool empty() const noexcept {
      usize h = head_.load(MEM_ACQ);
      usize t = tail_.load(MEM_ACQ);
      return h >= t;
    }

    [[nodiscard]] bool push(Job job) noexcept {
      usize h = head_.load(MEM_ACQ);
      usize t = tail_.load(MEM_RLX);
      if (t - h >= capacity_) {
        return false;
      }
      vector_[t & mask_].store(job, MEM_RLX);
      tail_.store(t + 1, MEM_CST);
      return true;
    }

    [[nodiscard]] Option<Job> pop() noexcept {
      usize t = tail_.load(MEM_RLX);
      if (t == 0) return NONE;
      t--;
      tail_.store(t, MEM_RLX);

      std::atomic_thread_fence(MEM_CST);
      usize h = head_.load(MEM_RLX);
      if (h > t) {
        tail_.store(t + 1, MEM_RLX);
        return NONE;
      }

      Option<Job> job = vector_[t & mask_].load(MEM_RLX);

      // Last item in queue: race thieves via CAS and reset `tail_` either way
      if (h == t) {
        if (!head_.compare_exchange_strong(h, h + 1, MEM_CST, MEM_RLX)) {
          job = NONE;
        }
        tail_.store(t + 1, MEM_RLX);
      }

      return job;
    }

    [[nodiscard]] Option<Job> steal() noexcept {
      // Skip the `seq_cst` fence when empty
      if (head_.load(MEM_RLX) >= tail_.load(MEM_RLX)) {
        return NONE;
      }

      usize h = head_.load(MEM_ACQ);
      std::atomic_thread_fence(MEM_CST);
      usize t = tail_.load(MEM_ACQ);
      if (h >= t) return NONE;

      Option<Job> job = vector_[h & mask_].load(MEM_RLX);
      if (!head_.compare_exchange_strong(h, h + 1, MEM_CST, MEM_RLX)) {
        job = NONE;
      }
      return job;
    }

  private:
    // Pad to separate cache lines so thieves don't invalidate owner writes
    alignas(64) a_usize head_{0};
    alignas(64) a_usize tail_{0};
    eastl::array<std::atomic<Job>, MAX_JOBS> vector_;
    usize capacity_;
    usize mask_;
  };

  class ThreadContext {
  public:
    [[nodiscard]] static ThreadContext create(
      eastl::unique_ptr<JobQueue> queue
    ) noexcept {
      return ThreadContext(eastl::move(queue));
    }

    constexpr ThreadContext() noexcept = default;

    [[nodiscard]] JobQueue* get_queue() const noexcept { return jobs_.get(); }

  private:
    eastl::unique_ptr<JobQueue> jobs_ = nullptr;

    explicit ThreadContext(eastl::unique_ptr<JobQueue> queue) noexcept
      : jobs_(eastl::move(queue)) {}
  };

  /// Concrete `ThreadPool` owning worker threads and Chase-Lev queues.
  class ThreadPoolImpl final : public ThreadPool {
  public:
    std::atomic_bool shutdown{false};
    eastl::fixed_vector<ThreadContext, MAX_THREADS, false> context;
    eastl::fixed_vector<std::jthread, MAX_THREADS, false> threads;

    std::mutex external_mutex;
    eastl::deque<Job> external_jobs;
    a_usize external_count{0};

    std::atomic<uint32_t> job_signal{0};
    std::atomic<uint32_t> sleeping_workers{0};

    ThreadPoolImpl() {
      usize cores = std::thread::hardware_concurrency();
      usize num_threads = (cores > 1) ? (cores - 1) : 1;
      if (num_threads > MAX_THREADS) num_threads = MAX_THREADS;

      for (usize i = 0; i < num_threads; ++i) {
        auto queue = eastl::make_unique<JobQueue>(MAX_JOBS);
        context.push_back(ThreadContext::create(eastl::move(queue)));
      }

      for (usize i = 0; i < num_threads; ++i) {
        threads.push_back(std::jthread([this, i]() {
          worker_loop(i);
        }));
      }
    }

    ~ThreadPoolImpl() override {
      shutdown.store(true, MEM_REL);
      job_signal.fetch_add(1, MEM_REL);
      job_signal.notify_all();
      threads.clear();
    }

  private:
    usize do_thread_count() const noexcept override {
      return threads.size();
    }

    void do_enqueue_job(Job job) override {
      if (context.empty()) return;
      {
        std::lock_guard<std::mutex> lock(external_mutex);
        external_jobs.push_back(job);
        external_count.fetch_add(1, MEM_CST);
      }
      if (sleeping_workers.load(MEM_CST) > 0) {
        job_signal.fetch_add(1, MEM_REL);
        job_signal.notify_one();
      }
    }

    void do_enqueue_batch(eastl::span<const Job> jobs) override {
      if (context.empty() || jobs.empty()) return;
      {
        std::lock_guard<std::mutex> lock(external_mutex);
        external_jobs.insert(external_jobs.end(), jobs.begin(), jobs.end());
        external_count.fetch_add(jobs.size(), MEM_CST);
      }
      if (sleeping_workers.load(MEM_CST) > 0) {
        job_signal.fetch_add(1, MEM_REL);
        job_signal.notify_all();
      }
    }

    Option<Job> do_try_pop_external() noexcept override {
      if (external_count.load(MEM_ACQ) == 0) return NONE;
      std::lock_guard<std::mutex> lock(external_mutex);
      if (external_jobs.empty()) return NONE;
      Job job = external_jobs.front();
      external_jobs.pop_front();
      external_count.fetch_sub(1, MEM_RLX);
      return job;
    }

    void worker_loop(usize thread_id) {
      eastl::array<char, 32> thread_name{};
      auto res = std::format_to_n(
        thread_name.data(),
        thread_name.size() - 1,
        "Prism Worker {}",
        thread_id
      );
      *res.out = '\0';
      tracy::SetThreadName(thread_name.data());

      auto& queue = *context[thread_id].get_queue();
      tls_local_queue = &queue;
      tls_pool_impl = this;
      tls_worker_index = thread_id;

      while (!shutdown.load(MEM_ACQ)) {
        if (auto job = queue.pop()) {
          job->execute();
          continue;
        }

        if (external_count.load(MEM_ACQ) > 0) {
          Job ext_job;
          bool has_ext = false;
          {
            std::lock_guard<std::mutex> lock(external_mutex);
            if (!external_jobs.empty()) {
              ext_job = external_jobs.front();
              external_jobs.pop_front();
              external_count.fetch_sub(1, MEM_RLX);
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
         * Increment `sleeping_workers` and snapshot `job_signal` before the
         * final queue sweep so concurrent pushes either bump the signal after
         * our snapshot or show up during the sweep (prevents missed wakeups).
         */
        if (!stole_work) {
          sleeping_workers.fetch_add(1, MEM_CST);
          uint32_t current_signal = job_signal.load(MEM_CST);
          bool has_work = (external_count.load(MEM_CST) > 0);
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
          if (!has_work && !shutdown.load(MEM_ACQ)) {
            job_signal.wait(current_signal, MEM_ACQ);
          }
          sleeping_workers.fetch_sub(1, MEM_RLX);
        }
      }

      tls_worker_index = 0;
      tls_pool_impl = nullptr;
      tls_local_queue = nullptr;
    }
  };

  void notify_workers() noexcept {
    if (!tls_pool_impl) return;
    tls_pool_impl->job_signal.fetch_add(1, MEM_REL);
    tls_pool_impl->job_signal.notify_all();
  }

  bool try_push_local_job(JobQueue* queue, Job job) noexcept {
    return queue ? queue->push(job) : false;
  }

  Option<Job> try_pop_local_job(JobQueue* queue) noexcept {
    return queue ? queue->pop() : NONE;
  }

  eastl::unique_ptr<ThreadPool> ThreadPool::create() {
    return eastl::make_unique<ThreadPoolImpl>();
  }

} // namespace core
