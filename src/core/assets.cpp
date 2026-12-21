module;
#include <EABase/eabase.h>
#include <EASTL/fixed_vector.h>
#include <EASTL/hash_map.h>
#include <EASTL/string.h>
#include <EASTL/vector.h>
#include "macros.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string_view>
#include <type_traits>
#include <utility>

/**
 * Generational handle-based asset pools and async ThreadPool asset loader.
 */
export module assets;
import aliases;
import thread_pool;

export namespace core {

  enum class AssetState : uint8_t {
    Empty = 0,
    Loading,
    Loaded,
    Failed
  };

  /**
   * 8-byte trivial generational handle into `AssetPool<T>`.
   * Safe to store directly inside SoA ECS components without refcount overhead.
   */
  template <typename T>
  struct AssetHandle {
    uint64_t raw = UINT64_MAX;

    static constexpr AssetHandle make(uint32_t index, uint32_t generation) noexcept {
      return AssetHandle{(static_cast<uint64_t>(generation) << 32) | static_cast<uint64_t>(index)};
    }

    constexpr uint32_t index() const noexcept { return static_cast<uint32_t>(raw & 0xFFFFFFFFull); }
    constexpr uint32_t generation() const noexcept { return static_cast<uint32_t>(raw >> 32); }
    constexpr bool is_valid() const noexcept { return index() != UINT32_MAX; }
    constexpr explicit operator bool() const noexcept { return is_valid(); }
    constexpr bool operator==(const AssetHandle&) const noexcept = default;
  };


  /**
   * Thread-safe generational storage pool for asset type `T`.
   */
  template <typename T>
  class AssetPool {
  public:
    using Handle = AssetHandle<T>;

    AssetPool() = default;
    ~AssetPool() = default;
    AssetPool(const AssetPool&) = delete;
    AssetPool& operator=(const AssetPool&) = delete;

    /** Synchronously inserts a ready-made asset `T` and returns its handle. */
    template <typename... Args>
    Handle emplace(Args&&... args) {
      std::unique_lock lock(mutex_);
      const uint32_t idx = alloc_slot_locked();
      Slot& s = *slots_[idx];
      s.asset = T(std::forward<Args>(args)...);
      s.state.store(AssetState::Loaded, mem_rel);
      return Handle::make(idx, s.generation);
    }

    /** Reserves a slot in `AssetState::Loading` and returns its handle immediately. */
    Handle reserve_loading(uint64_t path_hash, bool& out_already_started) {
      out_already_started = false;
      std::unique_lock lock(mutex_);
      if (path_hash != 0) {
        auto it = path_cache_.find(path_hash);
        if (it != path_cache_.end()) {
          const Handle existing = it->second;
          if (is_alive_locked(existing)) {
            out_already_started = true;
            return existing;
          }
        }
      }
      const uint32_t idx = alloc_slot_locked();
      Slot& s = *slots_[idx];
      s.path_hash = path_hash;
      s.state.store(AssetState::Loading, mem_rel);
      Handle h = Handle::make(idx, s.generation);
      if (path_hash != 0) path_cache_[path_hash] = h;
      return h;
    }

    /** Completes an async load for `handle`, publishing `asset` if generation still matches. */
    void finish_loading(Handle handle, T&& asset, bool success = true) {
      std::shared_lock lock(mutex_);
      if (!is_alive_locked(handle)) return;
      Slot& s = *slots_[handle.index()];
      if (success) {
        s.asset = std::move(asset);
        s.state.store(AssetState::Loaded, mem_rel);
      } else {
        s.state.store(AssetState::Failed, mem_rel);
      }
    }

    /** Returns `const T*` if `handle` is valid and `Loaded`, or `nullptr` otherwise. */
    [[nodiscard]] const T* get(Handle handle) const noexcept {
      if (!handle.is_valid()) [[unlikely]] return nullptr;
      std::shared_lock lock(mutex_);
      if (!is_alive_locked(handle)) [[unlikely]] return nullptr;
      const Slot& s = *slots_[handle.index()];
      if (s.state.load(mem_acq) != AssetState::Loaded) [[unlikely]] return nullptr;
      return &s.asset;
    }

    /** Returns mutable `T*` if `handle` is valid and `Loaded`, or `nullptr` otherwise. */
    [[nodiscard]] T* get_mut(Handle handle) noexcept {
      if (!handle.is_valid()) [[unlikely]] return nullptr;
      std::shared_lock lock(mutex_);
      if (!is_alive_locked(handle)) [[unlikely]] return nullptr;
      Slot& s = *slots_[handle.index()];
      if (s.state.load(mem_acq) != AssetState::Loaded) [[unlikely]] return nullptr;
      return &s.asset;
    }

    [[nodiscard]] AssetState state(Handle handle) const noexcept {
      if (!handle.is_valid()) [[unlikely]] return AssetState::Empty;
      std::shared_lock lock(mutex_);
      if (!is_alive_locked(handle)) [[unlikely]] return AssetState::Empty;
      return slots_[handle.index()]->state.load(mem_acq);
    }

    /** Unloads `handle`, increments its slot generation, and recycles the index. */
    bool unload(Handle handle) {
      if (!handle.is_valid()) [[unlikely]] return false;
      std::unique_lock lock(mutex_);
      if (!is_alive_locked(handle)) [[unlikely]] return false;

      Slot& s = *slots_[handle.index()];
      if (s.path_hash != 0) {
        path_cache_.erase(s.path_hash);
        s.path_hash = 0;
      }
      s.asset = T{};
      s.state.store(AssetState::Empty, mem_rel);
      ++s.generation;
      if (s.generation == 0) s.generation = 1; // Reserve 0 for invalid handles
      s.next_free = free_head_;
      free_head_ = handle.index();
      return true;
    }

  private:
    // Heap-stable per-slot box so `slots_` vector growth never invalidates in-flight async loads or readers
    struct Slot {
      T asset{};
      uint64_t path_hash = 0;
      uint32_t generation = 1;
      uint32_t next_free = UINT32_MAX;
      std::atomic<AssetState> state{AssetState::Empty};
    };

    bool is_alive_locked(Handle h) const noexcept {
      return h.index() < slots_.size() &&
        slots_[h.index()]->generation == h.generation() &&
        slots_[h.index()]->state.load(mem_rlx) != AssetState::Empty;
    }

    uint32_t alloc_slot_locked() {
      if (free_head_ != UINT32_MAX) {
        const uint32_t idx = free_head_;
        free_head_ = slots_[idx]->next_free;
        slots_[idx]->next_free = UINT32_MAX;
        return idx;
      }
      const uint32_t idx = static_cast<uint32_t>(slots_.size());
      slots_.push_back(std::make_unique<Slot>());
      return idx;
    }

    mutable std::shared_mutex mutex_;
    eastl::vector<std::unique_ptr<Slot>> slots_;
    eastl::hash_map<uint64_t, Handle> path_cache_;
    uint32_t free_head_ = UINT32_MAX;
  };

  /**
   * Central type-erased asset registry injectable as an ECS resource (`Res<AssetServer>` / `ResMut<AssetServer>`).
   */
  class AssetServer {
  public:
    AssetServer() = default;
    ~AssetServer() {
      for (auto& entry : pools_) {
        if (entry.ptr) entry.destroy(entry.ptr);
      }
    }

    AssetServer(const AssetServer&) = delete;
    AssetServer& operator=(const AssetServer&) = delete;

    template <typename T>
    AssetPool<T>& pool() {
      using RawT = std::remove_cvref_t<T>;
      const usize idx = pool_index<RawT>();
      {
        std::shared_lock rlock(registry_mutex_);
        if (idx < pools_.size() && pools_[idx].ptr != nullptr) [[likely]] {
          return *static_cast<AssetPool<RawT>*>(pools_[idx].ptr);
        }
      }
      std::unique_lock wlock(registry_mutex_);
      if (idx >= pools_.size()) pools_.resize(idx + 1);
      if (!pools_[idx].ptr) {
        pools_[idx].ptr = new AssetPool<RawT>();
        pools_[idx].destroy = +[](void* p) { delete static_cast<AssetPool<RawT>*>(p); };
      }
      return *static_cast<AssetPool<RawT>*>(pools_[idx].ptr);
    }

    /** Synchronously registers a procedural or pre-loaded asset `T`. */
    template <typename T, typename... Args>
    AssetHandle<std::remove_cvref_t<T>> add(Args&&... args) {
      return pool<std::remove_cvref_t<T>>().emplace(std::forward<Args>(args)...);
    }

    /**
     * Asynchronously loads asset `T` from `path` on `ThreadPool` using `loader(std::string_view) -> Option<T>`.
     * Deduplicates repeated loads of the same `path` while live.
     */
    template <typename T, typename LoaderFn>
    AssetHandle<T> load_async(std::string_view path, LoaderFn&& loader) {
      const uint64_t hash = hash_path(path);
      AssetPool<T>& p = pool<T>();

      // If already loaded or currently loading from cache, return existing handle immediately
      bool already_started = false;
      AssetHandle<T> handle = p.reserve_loading(hash, already_started);
      if (already_started) return handle;

      eastl::string owned_path(path.data(), path.size());
      ThreadPool::init().run([&p, handle, owned_path = std::move(owned_path), fn = std::forward<LoaderFn>(loader)]() mutable {
        Option<T> result = fn(std::string_view(owned_path.data(), owned_path.size()));
        if (result.has_value()) {
          p.finish_loading(handle, std::move(*result), true);
        } else {
          p.finish_loading(handle, T{}, false);
        }
      });

      return handle;
    }

    template <typename T>
    [[nodiscard]] const AssetPool<T>* try_pool() const noexcept {
      using RawT = std::remove_cvref_t<T>;
      const usize idx = pool_index<RawT>();
      std::shared_lock rlock(registry_mutex_);
      if (idx < pools_.size() && pools_[idx].ptr != nullptr) [[likely]] {
        return static_cast<const AssetPool<RawT>*>(pools_[idx].ptr);
      }
      return nullptr;
    }

    template <typename T>
    [[nodiscard]] const T* get(AssetHandle<T> handle) const noexcept {
      const auto* p = try_pool<T>();
      return p ? p->get(handle) : nullptr;
    }

    template <typename T>
    [[nodiscard]] AssetState state(AssetHandle<T> handle) const noexcept {
      const auto* p = try_pool<T>();
      return p ? p->state(handle) : AssetState::Empty;
    }

    template <typename T>
    [[nodiscard]] T* get_mut(AssetHandle<T> handle) {
      return pool<T>().get_mut(handle);
    }

    template <typename T>
    bool unload(AssetHandle<T> handle) {
      return pool<T>().unload(handle);
    }

  private:
    struct PoolEntry {
      void* ptr = nullptr;
      void (*destroy)(void*) = nullptr;
    };

    static inline a_usize next_pool_id_{0};

    template <typename T>
    static usize pool_index() noexcept {
      static const usize idx = next_pool_id_.fetch_add(1, mem_rlx);
      return idx;
    }

    static constexpr uint64_t hash_path(std::string_view sv) noexcept {
      uint64_t h = 14695981039346656037ull;
      for (char c : sv) {
        h ^= static_cast<uint8_t>(c);
        h *= 1099511628211ull;
      }
      return h == 0 ? 1 : h;
    }

    mutable std::shared_mutex registry_mutex_;
    eastl::vector<PoolEntry> pools_;
  };

} // export namespace core
