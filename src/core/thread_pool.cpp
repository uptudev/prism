module;
#include <atomic>
#include <memory>
#include <ranges>
#include <thread>

#include <eastl/array.h>
#include <eastl/fixed_vector.h>

export module thread_pool;
import aliases;
namespace {
  static constexpr usize kMaxJobs = 1024;
  static constexpr usize kMaxThreads = 128;
} // namespace

export namespace core {

  /**
   * Job
   *
   * A Job is simply two pointers; one points to the beginning of a chunk of Archetypal
   * data. The other points to the beginning of an array designating the Archetype's
   * registered components; this should be populated via an Archetype -> [Component]
   * mapping initialized at startup, or alternatively cached in the first chunk of
   * Archetype data.
   */
  class Job {
  private:
    void* data_location_;
    void* component_array_;
  };

  /**
   * JobQueue
   *
   * A JobQueue is a bounded Chase-Lev deque implementation that only properly utilizes
   * slower atomic instructions when the head and tail are the same, as a thief always
   * will do a full atomic acquiral of both tracking values before a CAS operation
   * to steal a value from the deque, but the owner thread will use relaxed order
   * and skips the CAS except when necessary.
   */
  class JobQueue {
  public:
    static JobQueue init(usize power_of_two_capacity);
    bool push(Job job);
    Option<Job> pop();
    Option<Job> steal();
  private:
    alignas(64) a_usize head_{0};
    alignas(64) a_usize tail_{0};
    eastl::array<std::atomic<Job>, kMaxJobs> vector_;
    usize capacity_;
    usize mask_;
    explicit JobQueue(usize power_of_two_capacity)
    : capacity_(power_of_two_capacity), mask_(power_of_two_capacity - 1) {}
  ~JobQueue() = default;
  JobQueue(const JobQueue&) = delete;
  JobQueue& operator=(const JobQueue&) = delete;
  };

  /**
   * ThreadContext
   *
   * ThreadContext contains all thread-local data for each thread in a threadpool.
   */
  class ThreadContext {
  public:
    static ThreadContext init() { return ThreadContext(); };
  private:
    std::shared_ptr<JobQueue> jobs_;
    std::weak_ptr<JobQueue> jobs_ref_;
  };

  class ThreadPool {
  public:
    static ThreadPool init();
  private:
    eastl::fixed_vector<std::jthread, kMaxThreads, false> threads_;
    eastl::fixed_vector<ThreadContext, kMaxThreads, false> context_;
  };

  JobQueue JobQueue::init(usize power_of_two_capacity) {
    return JobQueue(power_of_two_capacity);
  }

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
      // one item left; thieves will contest, so attempt CAS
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
    // one item left; owner will contest, so attempt CAS
    if (!head_.compare_exchange_strong(h, h + 1, mem_cst, mem_rlx))
      job = None;
    return job;
  }

  ThreadPool ThreadPool::init() {
    ThreadPool tp;
    int cores = std::thread::hardware_concurrency();
    int threads = (cores > 1) ? (cores - 1) : 1;
    if (threads > kMaxThreads) threads = kMaxThreads;
    // spin up threads, all running the same subroutines
    for (int i : std::views::iota(0, threads)) {
      tp.context_.push_back(ThreadContext::init());
    }
    return tp;
  }

} // namespace core
