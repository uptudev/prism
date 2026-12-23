module;
#include <atomic>
#include <cstdint>
#include <mutex>
#include <shared_mutex>

#include <EABase/eabase.h>
#include <EASTL/hash_map.h>
#include <EASTL/string.h>
#include <EASTL/string_view.h>
#include <EASTL/type_traits.h>
#include <EASTL/unique_ptr.h>
#include <EASTL/utility.h>
#include <EASTL/vector.h>

/**
 * Generational handle-based asset pools and async ThreadPool asset loader.
 */
export module assets;
import aliases;
import thread_pool;

export namespace core {

  /// Lifecycle state of an asset slot inside `AssetPool<T>`.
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

    /// Constructs a handle from a slot `index` and `generation`.
    [[nodiscard]] static constexpr AssetHandle create(
      uint32_t index,
      uint32_t generation
    ) noexcept {
      return AssetHandle{
        (static_cast<uint64_t>(generation) << 32) |
        static_cast<uint64_t>(index)
      };
    }

    /// Returns the 32-bit pool slot index.
    [[nodiscard]] constexpr uint32_t index() const noexcept {
      return static_cast<uint32_t>(raw & 0xFFFFFFFFull);
    }

    /// Returns the 32-bit slot generation counter.
    [[nodiscard]] constexpr uint32_t generation() const noexcept {
      return static_cast<uint32_t>(raw >> 32);
    }

    /// Returns true if the handle does not hold the sentinel index.
    [[nodiscard]] constexpr bool is_valid() const noexcept {
      return index() != UINT32_MAX;
    }

    [[nodiscard]] constexpr explicit operator bool() const noexcept {
      return is_valid();
    }

    [[nodiscard]] constexpr bool operator==(
      const AssetHandle&
    ) const noexcept = default;
  };

  /// Thread-safe generational storage pool for asset type `T`.
  template <typename T>
  class AssetPool {
  public:
    using Handle = AssetHandle<T>;

    AssetPool() = default;
    ~AssetPool() = default;
    AssetPool(const AssetPool&) = delete;
    AssetPool& operator=(const AssetPool&) = delete;

    /// Synchronously inserts a ready-made asset `T` and returns its handle.
    template <typename... Args>
    [[nodiscard]] Handle emplace(Args&&... args) {
      std::unique_lock lock(mutex_);
      const uint32_t idx = alloc_slot_locked();
      Slot& s = *slots_[idx];
      s.asset = T(eastl::forward<Args>(args)...);
      s.state.store(AssetState::Loaded, MEM_REL);
      return Handle::create(idx, s.generation);
    }

    /// Reserves a slot in `AssetState::Loading` and returns its handle.
    [[nodiscard]] Handle reserve_loading(
      uint64_t path_hash,
      bool& out_already_started
    ) {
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
      s.state.store(AssetState::Loading, MEM_REL);
      Handle h = Handle::create(idx, s.generation);
      if (path_hash != 0) path_cache_[path_hash] = h;
      return h;
    }

    /// Completes an async load for `handle` if its generation still matches.
    void finish_loading(Handle handle, T&& asset, bool success = true) {
      std::shared_lock lock(mutex_);
      if (!is_alive_locked(handle)) return;
      Slot& s = *slots_[handle.index()];
      if (success) {
        s.asset = eastl::move(asset);
        s.state.store(AssetState::Loaded, MEM_REL);
      } else {
        s.state.store(AssetState::Failed, MEM_REL);
      }
    }

    /// Returns `const T*` if `handle` is valid and `Loaded`, else `nullptr`.
    [[nodiscard]] const T* get(Handle handle) const noexcept {
      if (!handle.is_valid()) [[unlikely]] return nullptr;
      std::shared_lock lock(mutex_);
      if (!is_alive_locked(handle)) [[unlikely]] return nullptr;
      const Slot& s = *slots_[handle.index()];
      if (s.state.load(MEM_ACQ) != AssetState::Loaded) [[unlikely]] {
        return nullptr;
      }
      return &s.asset;
    }

    /// Returns mutable `T*` if `handle` is valid and `Loaded`, else `nullptr`.
    [[nodiscard]] T* get_mut(Handle handle) noexcept {
      if (!handle.is_valid()) [[unlikely]] return nullptr;
      std::shared_lock lock(mutex_);
      if (!is_alive_locked(handle)) [[unlikely]] return nullptr;
      Slot& s = *slots_[handle.index()];
      if (s.state.load(MEM_ACQ) != AssetState::Loaded) [[unlikely]] {
        return nullptr;
      }
      return &s.asset;
    }

    /// Returns the current lifecycle state of `handle`.
    [[nodiscard]] AssetState state(Handle handle) const noexcept {
      if (!handle.is_valid()) [[unlikely]] return AssetState::Empty;
      std::shared_lock lock(mutex_);
      if (!is_alive_locked(handle)) [[unlikely]] return AssetState::Empty;
      return slots_[handle.index()]->state.load(MEM_ACQ);
    }

    /// Unloads `handle`, increments its generation, and recycles the index.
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
      s.state.store(AssetState::Empty, MEM_REL);
      ++s.generation;
      if (s.generation == 0) s.generation = 1; // Reserve 0 for invalid handles
      s.next_free = free_head_;
      free_head_ = handle.index();
      return true;
    }

  private:
    // Heap-stable per-slot box so `slots_` vector growth never invalidates
    // in-flight async loads or readers
    struct Slot {
      T asset{};
      uint64_t path_hash = 0;
      uint32_t generation = 1;
      uint32_t next_free = UINT32_MAX;
      std::atomic<AssetState> state{AssetState::Empty};
    };

    [[nodiscard]] bool is_alive_locked(Handle h) const noexcept {
      return h.index() < slots_.size() &&
        slots_[h.index()]->generation == h.generation() &&
        slots_[h.index()]->state.load(MEM_RLX) != AssetState::Empty;
    }

    uint32_t alloc_slot_locked() {
      if (free_head_ != UINT32_MAX) {
        const uint32_t idx = free_head_;
        free_head_ = slots_[idx]->next_free;
        slots_[idx]->next_free = UINT32_MAX;
        return idx;
      }
      const uint32_t idx = static_cast<uint32_t>(slots_.size());
      slots_.push_back(eastl::make_unique<Slot>());
      return idx;
    }

    mutable std::shared_mutex mutex_;
    eastl::vector<eastl::unique_ptr<Slot>> slots_;
    eastl::hash_map<uint64_t, Handle> path_cache_;
    uint32_t free_head_ = UINT32_MAX;
  };

  /**
   * Central type-erased asset registry injectable as an ECS resource
   * (`Res<AssetServer>` / `ResMut<AssetServer>`).
   */
  class AssetServer {
  public:
    AssetServer() = default;
    ~AssetServer() = default;

    AssetServer(const AssetServer&) = delete;
    AssetServer& operator=(const AssetServer&) = delete;

    /// Returns the typed `AssetPool<T>`, creating it lazily if absent.
    template <typename T>
    [[nodiscard]] AssetPool<T>& pool() {
      using RawT = eastl::remove_cvref_t<T>;
      const usize idx = pool_index<RawT>();
      {
        std::shared_lock rlock(registry_mutex_);
        if (idx < pools_.size() && pools_[idx].ptr != nullptr) [[likely]] {
          return *static_cast<AssetPool<RawT>*>(pools_[idx].ptr.get());
        }
      }
      std::unique_lock wlock(registry_mutex_);
      if (idx >= pools_.size()) pools_.resize(idx + 1);
      if (!pools_[idx].ptr) {
        auto created = eastl::make_unique<AssetPool<RawT>>();
        pools_[idx].ptr = ErasedPoolPtr(
          created.release(),
          +[](void* p) {
            eastl::unique_ptr<AssetPool<RawT>> owned(
              static_cast<AssetPool<RawT>*>(p)
            );
          }
        );
      }
      return *static_cast<AssetPool<RawT>*>(pools_[idx].ptr.get());
    }

    /// Synchronously registers a procedural or pre-loaded asset `T`.
    template <typename T, typename... Args>
    [[nodiscard]] AssetHandle<eastl::remove_cvref_t<T>> add(Args&&... args) {
      using RawT = eastl::remove_cvref_t<T>;
      return pool<RawT>().emplace(eastl::forward<Args>(args)...);
    }

    /**
     * Asynchronously loads asset `T` from `path` on `thread_pool` using
     * `loader(eastl::string_view) -> Option<T>`. Deduplicates live loads.
     */
    template <typename T, typename LoaderFn>
    [[nodiscard]] AssetHandle<T> load_async(
      ThreadPool& thread_pool,
      eastl::string_view path,
      LoaderFn&& loader
    ) {
      const uint64_t hash = hash_path(path);
      AssetPool<T>& p = pool<T>();

      // Return existing handle immediately if already loaded or in-flight
      bool already_started = false;
      AssetHandle<T> handle = p.reserve_loading(hash, already_started);
      if (already_started) return handle;

      eastl::string owned_path(path.data(), path.size());
      thread_pool.run(
        [
          &p,
          handle,
          owned_path = eastl::move(owned_path),
          fn = eastl::forward<LoaderFn>(loader)
        ]() mutable {
          Option<T> result = fn(
            eastl::string_view(owned_path.data(), owned_path.size())
          );
          if (result.has_value()) {
            p.finish_loading(handle, eastl::move(*result), true);
          } else {
            p.finish_loading(handle, T{}, false);
          }
        }
      );

      return handle;
    }

    /// Returns a const pointer to `AssetPool<T>` if registered, else `nullptr`.
    template <typename T>
    [[nodiscard]] const AssetPool<T>* try_pool() const noexcept {
      using RawT = eastl::remove_cvref_t<T>;
      const usize idx = pool_index<RawT>();
      std::shared_lock rlock(registry_mutex_);
      if (idx < pools_.size() && pools_[idx].ptr != nullptr) [[likely]] {
        return static_cast<const AssetPool<RawT>*>(pools_[idx].ptr.get());
      }
      return nullptr;
    }

    /// Returns `const T*` for `handle` if loaded, else `nullptr`.
    template <typename T>
    [[nodiscard]] const T* get(AssetHandle<T> handle) const noexcept {
      const auto* p = try_pool<T>();
      return p ? p->get(handle) : nullptr;
    }

    /// Returns the lifecycle state for `handle`.
    template <typename T>
    [[nodiscard]] AssetState state(AssetHandle<T> handle) const noexcept {
      const auto* p = try_pool<T>();
      return p ? p->state(handle) : AssetState::Empty;
    }

    /// Returns mutable `T*` for `handle` if loaded, else `nullptr`.
    template <typename T>
    [[nodiscard]] T* get_mut(AssetHandle<T> handle) {
      return pool<T>().get_mut(handle);
    }

    /// Unloads `handle` from its pool and invalidates existing copies.
    template <typename T>
    bool unload(AssetHandle<T> handle) {
      return pool<T>().unload(handle);
    }

  private:
    using ErasedPoolPtr = eastl::unique_ptr<void, void (*)(void*)>;

    struct PoolEntry {
      ErasedPoolPtr ptr{nullptr, +[](void*) {}};
    };

    static inline a_usize next_pool_id_{0};

    template <typename T>
    [[nodiscard]] static usize pool_index() noexcept {
      static const usize idx = next_pool_id_.fetch_add(1, MEM_RLX);
      return idx;
    }

    [[nodiscard]] static constexpr uint64_t hash_path(
      eastl::string_view sv
    ) noexcept {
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
