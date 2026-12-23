module;
#include <cassert>
#include <cstddef>

#include <EABase/eabase.h>
#include <EASTL/span.h>
#include <EASTL/unique_ptr.h>
#include <EASTL/utility.h>
#include <EASTL/vector.h>

#include "../core/macros.hpp"

/**
 * Double-buffered per-worker event channels (`EventQueue`, `EventWriter`, and
 * `EventReader`).
 */
export module events;
import aliases;
import thread_pool;

export namespace ecs {

  /**
   * Double-buffered per-worker event channel for event payload `T`.
   * Worker threads push into cache-line-isolated write buffers during
   * execution; `swap_buffers()` promotes emitted events into a contiguous read
   * buffer on `world.flush()`.
   */
  template <typename T>
  class EventQueue {
  public:
    struct alignas(64) WorkerBuffer {
      eastl::vector<T> events;
    };

    explicit EventQueue(usize worker_count)
      : worker_count_(worker_count + 1),
        write_buffers_(eastl::make_unique<WorkerBuffer[]>(worker_count_)) {}

    ~EventQueue() = default;

    EventQueue(const EventQueue&) = delete;
    EventQueue& operator=(const EventQueue&) = delete;
    EventQueue(EventQueue&&) noexcept = default;
    EventQueue& operator=(EventQueue&&) noexcept = default;

    /**
     * Returns the write buffer for the calling worker thread (defaults to slot
     * 0 on the main thread).
     */
    [[nodiscard]] WorkerBuffer& local_buffer() noexcept {
      const usize idx =
        core::tls_local_queue ? (core::tls_worker_index + 1) : 0;
      assert(idx < worker_count_);
      return write_buffers_[idx];
    }

    /**
     * Promotes all worker write buffers into `front_buffer_` and clears write
     * slots.
     */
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

    /// Returns a contiguous read-only view over events promoted last frame.
    [[nodiscard]] eastl::span<const T> read_span() const noexcept {
      return eastl::span<const T>(front_buffer_.data(), front_buffer_.size());
    }

    /// Iterates all unswapped events currently queued in worker write buffers.
    template <typename Fn>
    void for_each_pending(Fn&& fn) {
      for (usize i = 0; i < worker_count_; ++i) {
        for (auto& event : write_buffers_[i].events) {
          fn(event);
        }
      }
    }

    /**
     * Clears worker write buffers without promoting to `front_buffer_` (for
     * consumed command queues).
     */
    void clear_write_buffers() noexcept {
      for (usize i = 0; i < worker_count_; ++i) {
        write_buffers_[i].events.clear();
      }
    }

    /// Clears both promoted and unswapped worker event buffers.
    void clear_all() noexcept {
      front_buffer_.clear();
      for (usize i = 0; i < worker_count_; ++i) {
        write_buffers_[i].events.clear();
      }
    }

  private:
    usize worker_count_ = 0;
    eastl::unique_ptr<WorkerBuffer[]> write_buffers_;
    eastl::vector<T> front_buffer_;
  };

  /// Thread-safe per-worker event emitter injected into systems.
  template <typename T>
  struct EventWriter {
    typename EventQueue<T>::WorkerBuffer* buffer = nullptr;

    /// Appends a copy of `event` into the worker's local buffer.
    EA_FORCE_INLINE void send(const T& event) const {
      buffer->events.push_back(event);
    }

    /// Moves `event` into the worker's local buffer.
    EA_FORCE_INLINE void send(T&& event) const {
      buffer->events.push_back(eastl::move(event));
    }

    /// Constructs an event in-place inside the worker's local buffer.
    template <typename... Args>
    EA_FORCE_INLINE T& emplace(Args&&... args) const {
      return buffer->events.emplace_back(eastl::forward<Args>(args)...);
    }
  };

  /// Read-only view over events emitted during the previous frame.
  template <typename T>
  struct EventReader {
    eastl::span<const T> events{};

    [[nodiscard]] constexpr auto begin() const noexcept {
      return events.begin();
    }

    [[nodiscard]] constexpr auto end() const noexcept {
      return events.end();
    }

    [[nodiscard]] constexpr bool empty() const noexcept {
      return events.empty();
    }

    [[nodiscard]] constexpr usize size() const noexcept {
      return events.size();
    }

    [[nodiscard]] constexpr const T& operator[](usize i) const noexcept {
      return events[i];
    }
  };

} // export namespace ecs
