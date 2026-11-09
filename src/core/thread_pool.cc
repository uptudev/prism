#include "core/thread_pool.h"

namespace core {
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
    if (t >= 0) return std::nullopt;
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
      // one item left; theives will contest, so attempt CAS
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
      tp.context_[i] = ThreadContext::init();
    }
    return tp;
  }

} // namespace core
