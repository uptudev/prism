module;
#include <bit>
#include <cassert>
#include <cstdint>

#include <EABase/eabase.h>
#include <EASTL/array.h>
#include <EASTL/unique_ptr.h>

/**
 * Deterministic `xoshiro256**` PRNG and cache-line-isolated per-worker RNG bank.
 */
export module rng;
import aliases;
import thread_pool;

export namespace core {

  /// SplitMix64 generator used to expand 64-bit seeds into 256-bit state.
  struct SplitMix64 {
    uint64_t state;

    constexpr explicit SplitMix64(uint64_t seed) noexcept : state(seed) {}

    /// Advances state and returns the next 64-bit mixed value.
    [[nodiscard]] constexpr uint64_t next() noexcept {
      uint64_t z = (state += 0x9e3779b97f4a7c15ull);
      z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
      z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
      return z ^ (z >> 31);
    }
  };

  /**
   * Fast, high-quality 64-bit PRNG (`xoshiro256**`) with `2^128` jump support
   * for disjoint multi-threaded worker streams.
   */
  class Xoshiro256StarStar {
  public:
    constexpr Xoshiro256StarStar() noexcept
      : Xoshiro256StarStar(0x123456789abcdef0ull) {}

    constexpr explicit Xoshiro256StarStar(uint64_t seed) noexcept {
      SplitMix64 sm(seed);
      s_[0] = sm.next();
      s_[1] = sm.next();
      s_[2] = sm.next();
      s_[3] = sm.next();
    }

    /// Generates a uniform 64-bit unsigned integer.
    [[nodiscard]] EA_FORCE_INLINE constexpr uint64_t next_u64() noexcept {
      const uint64_t result = std::rotl(s_[1] * 5ull, 7) * 9ull;
      const uint64_t t = s_[1] << 17;

      s_[2] ^= s_[0];
      s_[3] ^= s_[1];
      s_[1] ^= s_[2];
      s_[0] ^= s_[3];

      s_[2] ^= t;
      s_[3] = std::rotl(s_[3], 45);
      return result;
    }

    /// Generates a uniform float in `[0.0f, 1.0f)` using top 24 mantissa bits.
    [[nodiscard]] EA_FORCE_INLINE constexpr float next_f32() noexcept {
      return static_cast<float>(next_u64() >> 40) * (1.0f / 16777216.0f);
    }

    /// Generates a uniform float in `[min_val, max_val)`.
    [[nodiscard]] EA_FORCE_INLINE constexpr float range_f32(
      float min_val,
      float max_val
    ) noexcept {
      return min_val + (max_val - min_val) * next_f32();
    }

    /// Generates a uniform `uint32_t` in `[0, bound)` via Lemire's method.
    [[nodiscard]] EA_FORCE_INLINE constexpr uint32_t next_bounded(
      uint32_t bound
    ) noexcept {
      uint64_t m = static_cast<uint64_t>(static_cast<uint32_t>(next_u64())) *
        static_cast<uint64_t>(bound);
      uint32_t l = static_cast<uint32_t>(m);
      if (l < bound) {
        uint32_t t = -bound % bound;
        while (l < t) {
          m = static_cast<uint64_t>(static_cast<uint32_t>(next_u64())) *
            static_cast<uint64_t>(bound);
          l = static_cast<uint32_t>(m);
        }
      }
      return static_cast<uint32_t>(m >> 32);
    }

    /// Advances state by `2^128` calls to `next_u64()`.
    constexpr void jump() noexcept {
      constexpr eastl::array<uint64_t, 4> JUMP = {
        0x180ec6d33cfd0abaull,
        0xd5a61266f0c9392cull,
        0xa9582618e03fc9aaull,
        0x39abdc4529b1661cull
      };
      uint64_t s0 = 0;
      uint64_t s1 = 0;
      uint64_t s2 = 0;
      uint64_t s3 = 0;
      for (uint64_t mask : JUMP) {
        for (int b = 0; b < 64; ++b) {
          if (mask & (1ull << b)) {
            s0 ^= s_[0];
            s1 ^= s_[1];
            s2 ^= s_[2];
            s3 ^= s_[3];
          }
          (void)next_u64();
        }
      }
      s_[0] = s0;
      s_[1] = s1;
      s_[2] = s2;
      s_[3] = s3;
    }

  private:
    eastl::array<uint64_t, 4> s_{};
  };

  /// Default engine PRNG alias.
  using Rng = Xoshiro256StarStar;

  /**
   * Cache-line-isolated per-worker deterministic RNG bank.
   * Each worker gets a `2^128`-jumped stream derived from `base_seed`.
   */
  class WorkerRngPool {
  public:
    struct alignas(64) WorkerSlot {
      Rng rng;
    };

    explicit WorkerRngPool(
      usize worker_count,
      uint64_t base_seed = 0x9e3779b97f4a7c15ull
    ) : count_(worker_count + 1),
        slots_(eastl::make_unique<WorkerSlot[]>(count_)) {
      reseed(base_seed);
    }

    /// Reseeds all main-thread and worker streams from `seed`.
    void reseed(uint64_t seed) noexcept {
      base_seed_ = seed;
      Rng cursor(seed);
      for (usize i = 0; i < count_; ++i) {
        slots_[i].rng = cursor;
        cursor.jump();
      }
    }

    /// Returns the caller thread's isolated `Rng` stream.
    [[nodiscard]] Rng& local() noexcept {
      const usize idx = tls_local_queue ? (tls_worker_index + 1) : 0;
      assert(idx < count_);
      return slots_[idx].rng;
    }

    /// Returns the base seed used to initialize the pool.
    [[nodiscard]] uint64_t seed() const noexcept { return base_seed_; }

  private:
    uint64_t base_seed_ = 0;
    usize count_ = 0;
    eastl::unique_ptr<WorkerSlot[]> slots_;
  };

} // export namespace core
