#ifndef DGE_SRC_CORE_THREAD_POOL_H_
#define DGE_SRC_CORE_THREAD_POOL_H_

#include <atomic>
#include <cstddef>
#include <memory>
#include <optional>
#include <ranges>
#include <thread>

#include <eastl/array.h>
#include <eastl/fixed_vector.h>

namespace {
  static constexpr std::size_t kMaxJobs = 1024;
  static constexpr std::size_t kMaxThreads = 128;
} // namespace

namespace core {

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

} // namespace core
#endif  // DGE_SRC_CORE_THREAD_POOL_H_
