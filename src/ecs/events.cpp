module;
#include "EABase/eabase.h"
#include "EASTL/vector.h"
#include "../core/macros.hpp"

#include <cassert>
#include <cstddef>
#include <span>
#include <utility>

export module events;
import aliases;
import thread_pool;

export namespace ecs {


  /**
   * Double-buffered per-worker event channel for event payload `T`.
   * Worker threads push into cache-line-isolated write buffers during execution;
   * `swap_buffers()` promotes all emitted events into a contiguous read buffer on `world.flush()`.
   */
  template <typename T>
  class EventQueue {
  public:
    struct alignas(64) WorkerBuffer {
      eastl::vector<T> events;
    };

    explicit EventQueue(usize worker_count)
      : worker_count_(worker_count > 0 ? worker_count : 1),
        write_buffers_(new WorkerBuffer[worker_count_]) {}

    ~EventQueue() {
      delete[] write_buffers_;
    }

    EventQueue(const EventQueue&) = delete;
    EventQueue& operator=(const EventQueue&) = delete;

    EventQueue(EventQueue&& other) noexcept
      : worker_count_(other.worker_count_),
        write_buffers_(other.write_buffers_),
        front_buffer_(std::move(other.front_buffer_)) {
      other.worker_count_ = 0;
      other.write_buffers_ = nullptr;
    }

    EventQueue& operator=(EventQueue&& other) noexcept {
      if (this != &other) {
        delete[] write_buffers_;
        worker_count_ = other.worker_count_;
        write_buffers_ = other.write_buffers_;
        front_buffer_ = std::move(other.front_buffer_);
        other.worker_count_ = 0;
        other.write_buffers_ = nullptr;
      }
      return *this;
    }

    /** Returns the write buffer for the calling worker thread (defaults to slot 0 on main thread). */
    [[nodiscard]] WorkerBuffer& local_buffer() noexcept {
      const usize idx = core::tls_local_queue ? core::tls_worker_index : 0;
      assert(idx < worker_count_);
      return write_buffers_[idx];
    }

    /** Promotes all worker write buffers into `front_buffer_` and clears write slots. */
    void swap_buffers() {
      front_buffer_.clear();
      usize total = 0;
      for (usize i = 0; i < worker_count_; ++i) {
        total += write_buffers_[i].events.size();
      }
      if (total == 0) return;

      front_buffer_.reserve(total);
      for (usize i = 0; i < worker_count_; ++i) {
        auto& vec = write_buffers_[i].events;
        if (!vec.empty()) {
          front_buffer_.insert(front_buffer_.end(), vec.begin(), vec.end());
          vec.clear();
        }
      }
    }

    [[nodiscard]] std::span<const T> read_span() const noexcept {
      return std::span<const T>(front_buffer_.data(), front_buffer_.size());
    }

    /** Iterates all unswapped events currently queued in worker write buffers */
    template <typename Fn>
    void for_each_pending(Fn&& fn) {
      for (usize i = 0; i < worker_count_; ++i) {
        for (auto& event : write_buffers_[i].events) {
          fn(event);
        }
      }
    }

    /** Clears worker write buffers without promoting to `front_buffer_` (for consumed command queues). */
    void clear_write_buffers() noexcept {
      for (usize i = 0; i < worker_count_; ++i) {
        write_buffers_[i].events.clear();
      }
    }

    void clear_all() noexcept {
      front_buffer_.clear();
      for (usize i = 0; i < worker_count_; ++i) {
        write_buffers_[i].events.clear();
      }
    }

  private:
    usize worker_count_ = 0;
    WorkerBuffer* write_buffers_ = nullptr;
    eastl::vector<T> front_buffer_;
  };

  /** Thread-safe per-worker event emitter injected into systems. */
  template <typename T>
  struct EventWriter {
    typename EventQueue<T>::WorkerBuffer* buffer = nullptr;

    EA_FORCE_INLINE void send(const T& event) const {
      buffer->events.push_back(event);
    }

    EA_FORCE_INLINE void send(T&& event) const {
      buffer->events.push_back(std::move(event));
    }

    template <typename... Args>
    EA_FORCE_INLINE T& emplace(Args&&... args) const {
      return buffer->events.emplace_back(std::forward<Args>(args)...);
    }
  };

  /** Read-only view over events emitted during the previous frame. */
  template <typename T>
  struct EventReader {
    std::span<const T> events{};

    [[nodiscard]] constexpr auto begin() const noexcept { return events.begin(); }
    [[nodiscard]] constexpr auto end() const noexcept { return events.end(); }
    [[nodiscard]] constexpr bool empty() const noexcept { return events.empty(); }
    [[nodiscard]] constexpr usize size() const noexcept { return events.size(); }
    [[nodiscard]] constexpr const T& operator[](usize i) const noexcept { return events[i]; }
  };

} // namespace ecs
