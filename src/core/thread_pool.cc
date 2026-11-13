module;
#include <atomic>
#include <cstddef>
#include <memory>
#include <optional>
#include <ranges>
#include <thread>

#include <eastl/array.h>
#include <eastl/fixed_vector.h>

export module thread_pool;
namespace {
  static constexpr std::size_t kMaxJobs = 1024;
  static constexpr std::size_t kMaxThreads = 128;
} // namespace

export namespace core {

/*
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

/*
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
  static JobQueue init(std::size_t power_of_two_capacity);
  bool push(Job job);
  std::optional<Job> pop();
  std::optional<Job> steal();
private:
  alignas(64) std::atomic_size_t head_{0};
  alignas(64) std::atomic_size_t tail_{0};
  eastl::array<std::atomic<Job>, kMaxJobs> vector_;
  std::size_t capacity_;
  std::size_t mask_;
  explicit JobQueue(std::size_t power_of_two_capacity) 
    : capacity_(power_of_two_capacity), mask_(power_of_two_capacity - 1) {}
  ~JobQueue() = default;
  JobQueue(const JobQueue&) = delete;
  JobQueue& operator=(const JobQueue&) = delete;
};

/*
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

JobQueue JobQueue::init(std::size_t power_of_two_capacity) {
  return JobQueue(power_of_two_capacity);
}

bool JobQueue::push(Job job) {
  std::size_t h = head_.load(std::memory_order_acquire);
  std::size_t t = tail_.load(std::memory_order_relaxed);
  if (t - h >= capacity_) {
    return false;
  }
  vector_[t & mask_].store(job, std::memory_order_relaxed);
  tail_.store(t + 1, std::memory_order_release);
  return true;
}

std::optional<Job> JobQueue::pop() {
  std::size_t t = tail_.load(std::memory_order_relaxed);
  if (t == 0) return std::nullopt;
  t--;
  tail_.store(t, std::memory_order_relaxed);

  std::atomic_thread_fence(std::memory_order_seq_cst);
  std::size_t h = head_.load(std::memory_order_relaxed);
  if (h > t) {
    tail_.store(t + 1, std::memory_order_relaxed);
    return std::nullopt;
  }

  std::optional<Job> job = vector_[t & mask_].load(std::memory_order_relaxed);

  if (h == t) {
    // one item left; thieves will contest, so attempt CAS
    if (!head_.compare_exchange_strong(h, h + 1, std::memory_order_seq_cst, std::memory_order_relaxed)) 
      job = std::nullopt;
    tail_.store(t + 1, std::memory_order_relaxed);
  }

  return job;
}

std::optional<Job> JobQueue::steal() {
  std::size_t h = head_.load(std::memory_order_acquire);
  std::atomic_thread_fence(std::memory_order_seq_cst);
  std::size_t t = tail_.load(std::memory_order_acquire);
  if (h >= t) return std::nullopt;

  std::optional<Job> job = vector_[h & mask_].load(std::memory_order_relaxed);
  if (!head_.compare_exchange_strong(h, h + 1, std::memory_order_seq_cst, std::memory_order_relaxed))
    job = std::nullopt;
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
