module;
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>

#include <EABase/eabase.h>
#include <EASTL/algorithm.h>
#include <EASTL/array.h>
#include <EASTL/fixed_vector.h>
#include <EASTL/tuple.h>
#include <EASTL/type_traits.h>
#include <EASTL/utility.h>
#include <EASTL/vector.h>
#include <tracy/Tracy.hpp>

#include "../core/macros.hpp"

#if defined(__x86_64__) || defined(_M_X64) || \
    defined(__i386__) || defined(_M_IX86)
  #include <immintrin.h>
#elif defined(__ARM_NEON) || defined(__aarch64__)
  #include <arm_neon.h>
#endif

/**
 * Broad-phase spatial hash grid and compile-time narrow-phase collision
 * evaluation pipeline.
 */
export module collisions;
import aliases;
import archetypes;
import clock;
import commands;
import components;
import entities;
import generics;
import thread_pool;
import view;
import world;

export namespace ecs {

  /// Portable L1 data cache prefetch hint.
  EA_FORCE_INLINE void prefetch_l1(const void* ptr) noexcept {
#if defined(__GNUC__) || defined(__clang__)
    __builtin_prefetch(ptr, 0, 3);
#elif defined(_M_X64) || defined(_M_IX86)
    _mm_prefetch(static_cast<const char*>(ptr), _MM_HINT_T0);
#endif
  }

  /// Pairwise contact geometry passed to collision evaluation rules.
  struct ContactInfo {
    float dist_sq;
    float r_sum;
  };

  /// Concept satisfied when `ArchList` contains every component in `ReqList`.
  template <typename ArchList, typename ReqList>
  concept ArchetypeMatchesList = []<typename... Cs>(gen::List<Cs...>) consteval {
    return gen::ContainsAll<ArchList, Cs...>;
  }(ReqList{});

  /// Concept satisfied by collision rules defining read/accumulation lists.
  template <typename R>
  concept CollisionRule = requires {
    typename R::SelfRead;
    typename R::OtherRead;
    typename R::SelfAccum;
    typename R::OtherAccum;
  };

  /// Concept satisfied when a `CollisionRule` defines a `SelfApply` system.
  template <typename R>
  concept HasSelfApply = CollisionRule<R> && requires {
    typename R::SelfApply;
    typename R::SelfApply::Components;
  };

  /// Concept satisfied when a `CollisionRule` defines an `OtherApply` system.
  template <typename R>
  concept HasOtherApply = CollisionRule<R> && requires {
    typename R::OtherApply;
    typename R::OtherApply::Components;
  };

  /// Concept satisfied by archetypes participating in broad-phase sphere tests.
  template <typename Arch>
  concept CollidableArchetype =
    gen::ContainsAll<typename Arch::Components, Position, BoundingSphere>;

  /// Compile-time dispatched narrow-phase collision accumulation and resolution.
  class CollisionPipeline {
  public:
    /// Builds per-archetype bitmasks of valid interacting partner archetypes.
    template <typename RuleList, typename WorldType>
    [[nodiscard]] static consteval auto build_interaction_masks() noexcept {
      using ArchTuple = typename WorldType::ArchetypeTuple;
      constexpr usize K = eastl::tuple_size_v<ArchTuple>;
      eastl::array<uint64_t, K> masks{};
      if constexpr (!eastl::is_void_v<RuleList>) {
        [&]<typename... Rules>(gen::List<Rules...>) {
          auto add_rule = [&]<typename R>() {
            [&]<usize... Is>(eastl::index_sequence<Is...>) {
              ([&]<usize I>(eastl::integral_constant<usize, I>) {
                using ArchA = eastl::tuple_element_t<I, ArchTuple>;
                [&]<usize... Js>(eastl::index_sequence<Js...>) {
                  ([&]<usize J>(eastl::integral_constant<usize, J>) {
                    using ArchB = eastl::tuple_element_t<J, ArchTuple>;
                    constexpr bool AB =
                      ArchetypeMatchesList<
                        typename ArchA::Components, typename R::SelfRead
                      > &&
                      ArchetypeMatchesList<
                        typename ArchB::Components, typename R::OtherRead
                      > &&
                      gen::InList<
                        typename R::SelfAccum, typename ArchA::Components
                      > &&
                      gen::InList<
                        typename R::OtherAccum, typename ArchB::Components
                      >;
                    if constexpr (AB) {
                      masks[I] |= (1ull << J);
                      masks[J] |= (1ull << I);
                    }
                  }(eastl::integral_constant<usize, Js>{}), ...);
                }(eastl::make_index_sequence<K>());
              }(eastl::integral_constant<usize, Is>{}), ...);
            }(eastl::make_index_sequence<K>());
          };
          (add_rule.template operator()<Rules>(), ...);
        }(RuleList{});
      } else {
        for (usize i = 0; i < K; ++i) masks[i] = ~0ull;
      }
      return masks;
    }
    /// Evaluates all collision rules across broad-phase candidate pairs.
    template <typename RuleList, typename WorldType>
    static void accumulate(WorldType& world) {
      [&]<typename... Rules>(gen::List<Rules...>) {
        (accumulate_rule<Rules>(world), ...);
      }(RuleList{});
    }

    /// Applies accumulated collision impulses/damage across matching archetypes.
    template <typename RuleList, typename WorldType>
    static void resolve_par(WorldType& world, float dt) {
      [&]<typename... Rules>(gen::List<Rules...>) {
        (resolve_rule<Rules>(world, dt), ...);
      }(RuleList{});
    }

    template <CollisionRule Rule, typename WorldType, usize I, usize J>
    static consteval auto make_eval_cell() noexcept {
      using ArchTuple = typename WorldType::ArchetypeTuple;
      using EvalFn = void (*)(
        WorldType&, const ContactInfo&, uint32_t, uint32_t
      );
      using ArchA = eastl::tuple_element_t<I, ArchTuple>;
      using ArchB = eastl::tuple_element_t<J, ArchTuple>;
      using SelfRead = typename Rule::SelfRead;
      using OtherRead = typename Rule::OtherRead;
      using SelfAccum = typename Rule::SelfAccum;
      using OtherAccum = typename Rule::OtherAccum;

      if constexpr (
        ArchetypeMatchesList<typename ArchA::Components, SelfRead> &&
        ArchetypeMatchesList<typename ArchB::Components, OtherRead> &&
        gen::InList<SelfAccum, typename ArchA::Components> &&
        gen::InList<OtherAccum, typename ArchB::Components>
      ) {
        return static_cast<EvalFn>(
          +[](WorldType& w, const ContactInfo& c, uint32_t ra, uint32_t rb) {
            auto& a = w.template get_archetype<ArchA>();
            auto& b = w.template get_archetype<ArchB>();
            [&]<typename... SCs, typename... OCs>(
              gen::List<SCs...>,
              gen::List<OCs...>
            ) {
              Rule::evaluate(
                c,
                a.template get_row<SCs>().get(ra)...,
                b.template get_row<OCs>().get(rb)...,
                a.template get_row<SelfAccum>().get(ra),
                b.template get_row<OtherAccum>().get(rb)
              );
            }(SelfRead{}, OtherRead{});
          }
        );
      } else {
        return static_cast<EvalFn>(nullptr);
      }
    }

  private:
    template <CollisionRule Rule, typename WorldType>
    static void accumulate_rule(WorldType& world) {
      ZoneScopedN("CollisionPipeline::accumulate");
      using ArchTuple = typename WorldType::ArchetypeTuple;
      constexpr usize K = eastl::tuple_size_v<ArchTuple>;
      using EvalFn = void (*)(
        WorldType&, const ContactInfo&, uint32_t, uint32_t
      );
      using SelfRead = typename Rule::SelfRead;
      using OtherRead = typename Rule::OtherRead;
      using SelfAccum = typename Rule::SelfAccum;
      using OtherAccum = typename Rule::OtherAccum;

      static constexpr auto TABLE =
        []<usize... Is>(eastl::index_sequence<Is...>) {
          return eastl::array<eastl::array<EvalFn, K>, K>{
            []<usize I, usize... Js>(
              eastl::integral_constant<usize, I>,
              eastl::index_sequence<Js...>
            ) {
              return eastl::array<EvalFn, K>{
                make_eval_cell<Rule, WorldType, I, Js>()...
              };
            }(
              eastl::integral_constant<usize, Is>{},
              eastl::make_index_sequence<K>{}
            )...
          };
        }(eastl::make_index_sequence<K>());

      constexpr bool ASYMMETRIC =
        !eastl::is_same_v<SelfRead, OtherRead> ||
        !eastl::is_same_v<SelfAccum, OtherAccum>;

      struct AccumJob {
        WorldType* world;
        const CollisionBucket* bucket;
        a_usize* pending;
      };

      eastl::fixed_vector<AccumJob, core::MAX_THREADS + 1, true> jobs;
      a_usize pending{0};
      world.for_each_collision_bucket([&](const CollisionBucket& bucket) {
        if (!bucket.pairs.empty()) {
          jobs.push_back(AccumJob{&world, &bucket, &pending});
        }
      });

      if (jobs.empty()) return;
      pending.store(jobs.size(), MEM_RLX);
      core::JobQueue* q = core::tls_local_queue;

      auto run = +[](void* raw) {
        ZoneScopedN("CollisionPipeline::AccumulateBucket");
        auto* j = static_cast<AccumJob*>(raw);
        for (const CollisionPair& p : j->bucket->pairs) {
          const ContactInfo info{p.dist_sq, p.r_sum};
          if (auto fn = TABLE[p.arch_a][p.arch_b]) {
            fn(*j->world, info, p.row_a, p.row_b);
          }
          if constexpr (ASYMMETRIC) {
            if (auto fn = TABLE[p.arch_b][p.arch_a]) {
              fn(*j->world, info, p.row_b, p.row_a);
            }
          }
        }
        j->pending->fetch_sub(1, MEM_REL);
      };

      for (auto& jd : jobs) {
        if (!core::try_push_local_job(q, core::Job(run, &jd))) [[unlikely]] {
          run(&jd);
        }
      }
      core::notify_workers();
      while (pending.load(MEM_ACQ) > 0) {
        if (auto job = core::try_pop_local_job(q)) {
          job->execute();
        } else {
          core::cpu_pause();
        }
      }
    }

    template <CollisionRule Rule, typename WorldType>
    static void resolve_rule(WorldType& world, float dt) {
      if constexpr (HasSelfApply<Rule>) {
        [&]<typename... Cs>(gen::List<Cs...>) {
          world.template view<Cs..., typename Rule::SelfAccum>()
            .template par_each<typename Rule::SelfApply>(dt);
        }(typename Rule::SelfApply::Components{});
      }
      if constexpr (HasOtherApply<Rule>) {
        [&]<typename... Cs>(gen::List<Cs...>) {
          world.template view<Cs..., typename Rule::OtherAccum>()
            .template par_each<typename Rule::OtherApply>(dt);
        }(typename Rule::OtherApply::Components{});
      }
    }
  };

  /// Cumulative broad-phase build and query timing counters.
  struct GridTimingStats {
    double build_ms = 0.0;
    double query_ms = 0.0;
    uint64_t frames = 0;
  };

  /// Multi-threaded Morton-hashed spatial grid for broad-phase sphere culling.
  class SpatialGrid {
  public:
    static constexpr uint32_t MIN_TABLE_BITS = 14;
    static constexpr uint32_t MAX_TABLE_BITS = 20;
    static constexpr uint32_t MAX_TABLE_SIZE = 1u << MAX_TABLE_BITS;
    static constexpr usize MAX_WORKERS = core::MAX_THREADS + 1;
    static constexpr float LARGE_RADIUS_CAP = 4.0f;

    struct BucketSpan {
      uint32_t offset;
      uint32_t count;
    };

    struct LargeProxy {
      float x;
      float y;
      float z;
      float radius;
      uint32_t row;
      uint16_t arch_idx;
    };

    explicit SpatialGrid(float min_cell_size = 2.0f);

    /// Returns cumulative build and query timing statistics.
    [[nodiscard]] const GridTimingStats& timing_stats() const noexcept {
      return stats_;
    }

    /// Rebuilds the spatial hash grid and populates per-worker candidate pairs.
    template <typename RuleList = void, typename WorldType>
    void rebuild_and_query(WorldType& world) {
      const auto t0 = std::chrono::steady_clock::now();
      world.for_each_collision_bucket(
        [](CollisionBucket& b) { b.pairs.clear(); }
      );
      eastl::fixed_vector<ArchSpan, 64, true> spans;
      usize total_n = 0;
      uint16_t arch_idx = 0;
      uint64_t live_arch_mask = 0;

      eastl::apply([&](auto&... archs) {
        auto inspect = [&](auto& arch) {
          using Arch = eastl::decay_t<decltype(arch)>;
          if constexpr (CollidableArchetype<Arch>) {
            const uint32_t n = static_cast<uint32_t>(arch.count);
            if (n > 0) {
              auto [px, py, pz] = arch.template get_row<Position>().span();
              auto [pr] = arch.template get_row<BoundingSphere>().span();
              spans.push_back(ArchSpan{
                arch.get_entities().data(),
                px,
                py,
                pz,
                pr,
                total_n,
                n,
                arch_idx
              });
              total_n += n;
              live_arch_mask |= (1ull << arch_idx);
            }
          }
          ++arch_idx;
        };
        (inspect(archs), ...);
      }, world.archetypes());

      if (total_n < 2) return;

      usize normal_n = 0;
      uint32_t table_mask = 0;
      build_grid_impl(
        spans.data(),
        spans.size(),
        total_n,
        world.worker_count(),
        normal_n,
        table_mask
      );

      const auto t1 = std::chrono::steady_clock::now();
      query_parallel<RuleList>(
        world,
        normal_n,
        table_mask,
        live_arch_mask,
        spans.data(),
        spans.size()
      );
      const auto t2 = std::chrono::steady_clock::now();

      stats_.build_ms +=
        std::chrono::duration<double, std::milli>(t1 - t0).count();
      stats_.query_ms +=
        std::chrono::duration<double, std::milli>(t2 - t1).count();
      stats_.frames++;
    }

  private:
    struct ArchSpan {
      const Entity* ents;
      const float* px;
      const float* py;
      const float* pz;
      const BoundingSphere* pr;
      usize base_offset;
      uint32_t count;
      uint16_t arch_idx;
    };

    void build_grid_impl(
      const ArchSpan* spans,
      usize span_count,
      usize total_n,
      usize worker_count,
      usize& out_normal_n,
      uint32_t& out_table_mask
    );

    [[nodiscard]] static EA_FORCE_INLINE int32_t fast_floor(float x) noexcept {
      int32_t i = static_cast<int32_t>(x);
      return i - (x < static_cast<float>(i));
    }

    [[nodiscard]] static EA_FORCE_INLINE uint32_t part1by2(uint32_t n) noexcept {
      n &= 0x000003ffu;
      n = (n ^ (n << 16)) & 0xff0000ffu;
      n = (n ^ (n << 8)) & 0x0300f00fu;
      n = (n ^ (n << 4)) & 0x030c30c3u;
      n = (n ^ (n << 2)) & 0x09249249u;
      return n;
    }
    [[nodiscard]] static EA_FORCE_INLINE uint32_t hash_cell(
      int32_t cx,
      int32_t cy,
      int32_t cz,
      uint32_t mask
    ) noexcept {
      const uint32_t ux = static_cast<uint32_t>(cx) & 0x3ffu;
      const uint32_t uy = static_cast<uint32_t>(cy) & 0x3ffu;
      const uint32_t uz = static_cast<uint32_t>(cz) & 0x3ffu;
      uint32_t m = part1by2(ux) | (part1by2(uy) << 1) | (part1by2(uz) << 2);
      m ^= (m >> 17);
      return m & mask;
    }

    [[nodiscard]] static EA_FORCE_INLINE uint32_t hash_pos(
      float x,
      float y,
      float z,
      float inv_cs,
      uint32_t mask
    ) noexcept {
      return hash_cell(
        fast_floor(x * inv_cs),
        fast_floor(y * inv_cs),
        fast_floor(z * inv_cs),
        mask
      );
    }

    template <typename RuleList, typename WorldType>
    void query_parallel(
      WorldType& world,
      usize n,
      uint32_t table_mask,
      uint64_t live_arch_mask,
      const ArchSpan* spans,
      usize span_count
    ) {
      ZoneScopedN("SpatialGrid::query");
      struct QueryJob {
        const SpatialGrid* grid;
        WorldType* world;
        usize start;
        usize end;
        uint32_t mask;
        uint64_t live_mask;
        uint64_t skip_mask;
        const ArchSpan* spans;
        usize span_count;
        a_usize* pending;
      };

      constexpr static auto BASE_MASKS =
        CollisionPipeline::build_interaction_masks<RuleList, WorldType>();
      eastl::array<uint32_t, 64> arch_counts{};
      for (usize si = 0; si < span_count; ++si) {
        arch_counts[spans[si].arch_idx] = spans[si].count;
      }

      uint64_t skip_query_mask = 0;
      for (usize i = 0; i < BASE_MASKS.size(); ++i) {
        const uint64_t m = BASE_MASKS[i] & live_arch_mask;
        if (m == 0) {
          skip_query_mask |= (1ull << i);
          continue;
        }
        if ((m & (1ull << i)) == 0) {
          bool all_partners_smaller = true;
          for (usize j = 0; j < BASE_MASKS.size(); ++j) {
            if ((m & (1ull << j)) != 0) {
              if (
                arch_counts[j] > arch_counts[i] ||
                (arch_counts[j] == arch_counts[i] && j < i)
              ) {
                all_partners_smaller = false;
                break;
              }
            }
          }
          if (all_partners_smaller) skip_query_mask |= (1ull << i);
        }
      }

      const usize target_slices =
        eastl::max<usize>(1, world.worker_count() * 2);
      const usize chunk = eastl::max<usize>(
        256,
        align_up((n + target_slices - 1) / target_slices, 16)
      );
      eastl::fixed_vector<QueryJob, 1024, true> jobs;
      a_usize pending{0};

      for (usize s = 0; s < n; s += chunk) {
        jobs.push_back(QueryJob{
          this,
          &world,
          s,
          eastl::min(s + chunk, n),
          table_mask,
          live_arch_mask,
          skip_query_mask,
          spans,
          span_count,
          &pending
        });
      }
      pending.store(jobs.size(), MEM_RLX);
      core::JobQueue* q = core::tls_local_queue;
      constexpr static eastl::array<eastl::array<int32_t, 3>, 27> ALL_OFFSETS{{
        {{0, 0, 0}}, {{1, 0, 0}}, {{-1, 1, 0}}, {{0, 1, 0}}, {{1, 1, 0}},
        {{-1, -1, 1}}, {{0, -1, 1}}, {{1, -1, 1}},
        {{-1, 0, 1}}, {{0, 0, 1}}, {{1, 0, 1}},
        {{-1, 1, 1}}, {{0, 1, 1}}, {{1, 1, 1}},
        {{-1, 0, 0}}, {{1, -1, 0}}, {{0, -1, 0}}, {{-1, -1, 0}},
        {{-1, -1, -1}}, {{0, -1, -1}}, {{1, -1, -1}},
        {{-1, 0, -1}}, {{0, 0, -1}}, {{1, 0, -1}},
        {{-1, 1, -1}}, {{0, 1, -1}}, {{1, 1, -1}}
      }};

      auto run = +[](void* raw) {
        ZoneScopedN("Grid::QueryChunk");
        auto* j = static_cast<QueryJob*>(raw);
        const float* __restrict sx_arr = j->grid->sorted_x_.data();
        const float* __restrict sy_arr = j->grid->sorted_y_.data();
        const float* __restrict sz_arr = j->grid->sorted_z_.data();
        const float* __restrict sr_arr = j->grid->sorted_r_.data();
        const uint64_t* __restrict smeta_arr = j->grid->sorted_meta_.data();

        const BucketSpan* __restrict buckets = j->grid->buckets_.data();
        const float inv_cs = j->grid->inv_cell_size_;
        const float half_cs = 0.5f * j->grid->cell_size_;
        const uint32_t mask = j->mask;
        const LargeProxy* __restrict large = j->grid->large_proxies_.data();
        const usize large_count = j->grid->large_proxies_.size();

        constexpr static auto BASE_MASKS =
          CollisionPipeline::build_interaction_masks<RuleList, WorldType>();
        eastl::array<uint64_t, BASE_MASKS.size()> interact_masks{};
        for (usize m = 0; m < BASE_MASKS.size(); ++m) {
          interact_masks[m] = BASE_MASKS[m] & j->live_mask;
        }

        auto eval_pair = [&](
          uint16_t a_arch,
          uint16_t b_arch,
          uint32_t a_row,
          uint32_t b_row,
          float d2,
          float r_sum
        ) LAMBDA_FORCE_INLINE {
          if constexpr (!eastl::is_void_v<RuleList>) {
            const ContactInfo info{d2, r_sum};
            [&]<CollisionRule... Rules>(gen::List<Rules...>) LAMBDA_FORCE_INLINE {
              auto dispatch_rule = [&]<CollisionRule R>() LAMBDA_FORCE_INLINE {
                using ArchTuple = typename WorldType::ArchetypeTuple;
                constexpr usize K = eastl::tuple_size_v<ArchTuple>;
                using EvalFn = void (*)(
                  WorldType&, const ContactInfo&, uint32_t, uint32_t
                );
                static constexpr auto TABLE =
                  []<usize... Is>(eastl::index_sequence<Is...>) {
                    return eastl::array<eastl::array<EvalFn, K>, K>{
                      []<usize I, usize... Js>(
                        eastl::integral_constant<usize, I>,
                        eastl::index_sequence<Js...>
                      ) {
                        return eastl::array<EvalFn, K>{
                          CollisionPipeline::make_eval_cell<
                            R, WorldType, I, Js
                          >()...
                        };
                      }(
                        eastl::integral_constant<usize, Is>{},
                        eastl::make_index_sequence<K>{}
                      )...
                    };
                  }(eastl::make_index_sequence<K>());

                constexpr bool ASYMMETRIC =
                  !eastl::is_same_v<
                    typename R::SelfRead, typename R::OtherRead
                  > ||
                  !eastl::is_same_v<
                    typename R::SelfAccum, typename R::OtherAccum
                  >;

                if (auto fn = TABLE[a_arch][b_arch]) {
                  fn(*j->world, info, a_row, b_row);
                }
                if constexpr (ASYMMETRIC) {
                  if (auto fn = TABLE[b_arch][a_arch]) {
                    fn(*j->world, info, b_row, a_row);
                  }
                }
              };
              (dispatch_rule.template operator()<Rules>(), ...);
            }(RuleList{});
          }
        };

        auto test_bucket = [&](
          uint32_t idx_a,
          float ax,
          float ay,
          float az,
          float a_rad,
          uint16_t a_arch,
          uint32_t a_row,
          uint64_t a_mask,
          BucketSpan span,
          bool check_self_order,
          bool allow_unskipped_b
        ) LAMBDA_FORCE_INLINE {
          const uint32_t k_start = span.offset;
          const uint32_t k_end = k_start + span.count;
          uint32_t k = k_start;

          auto emit_candidate = [&](uint32_t b_idx) LAMBDA_FORCE_INLINE {
            const uint64_t b_meta = smeta_arr[b_idx];
            const uint16_t b_arch = static_cast<uint16_t>(b_meta >> 32);
            const uint64_t b_bit = 1ull << b_arch;
            if ((a_mask & b_bit) == 0) return;

            const bool b_is_skipped = (j->skip_mask & b_bit) != 0;
            if (!b_is_skipped) {
              if (!allow_unskipped_b) return;
              if (check_self_order && b_idx <= idx_a) return;
            }

            const float rx = sx_arr[b_idx] - ax;
            const float ry = sy_arr[b_idx] - ay;
            const float rz = sz_arr[b_idx] - az;
            const float rs = a_rad + sr_arr[b_idx];
            eval_pair(
              a_arch,
              b_arch,
              a_row,
              static_cast<uint32_t>(b_meta),
              rx * rx + ry * ry + rz * rz,
              rs
            );
          };
#if defined(__AVX2__)
          const __m256 vax = _mm256_set1_ps(ax);
          const __m256 vay = _mm256_set1_ps(ay);
          const __m256 vaz = _mm256_set1_ps(az);
          const __m256 var = _mm256_set1_ps(a_rad);

          for (; k < k_end; k += 8) {
            const __m256 dx = _mm256_sub_ps(_mm256_loadu_ps(sx_arr + k), vax);
            const __m256 dy = _mm256_sub_ps(_mm256_loadu_ps(sy_arr + k), vay);
            const __m256 dz = _mm256_sub_ps(_mm256_loadu_ps(sz_arr + k), vaz);
            const __m256 r_sum =
              _mm256_add_ps(_mm256_loadu_ps(sr_arr + k), var);

            const __m256 d2 = _mm256_add_ps(
              _mm256_mul_ps(dx, dx),
              _mm256_add_ps(_mm256_mul_ps(dy, dy), _mm256_mul_ps(dz, dz))
            );
            const __m256 r2 = _mm256_mul_ps(r_sum, r_sum);
            uint32_t hit_mask = static_cast<uint32_t>(
              _mm256_movemask_ps(_mm256_cmp_ps(d2, r2, _CMP_LE_OQ))
            );

            const uint32_t rem = k_end - k;
            if (rem < 8u) hit_mask &= ((1u << rem) - 1u);

            while (hit_mask != 0) [[unlikely]] {
              const uint32_t lane =
                static_cast<uint32_t>(std::countr_zero(hit_mask));
              hit_mask &= (hit_mask - 1u);
              emit_candidate(k + lane);
            }
          }

#elif defined(__SSE2__) || defined(_M_X64)
          const __m128 vax = _mm_set1_ps(ax);
          const __m128 vay = _mm_set1_ps(ay);
          const __m128 vaz = _mm_set1_ps(az);
          const __m128 var = _mm_set1_ps(a_rad);

          for (; k < k_end; k += 4) {
            const __m128 dx = _mm_sub_ps(_mm_loadu_ps(sx_arr + k), vax);
            const __m128 dy = _mm_sub_ps(_mm_loadu_ps(sy_arr + k), vay);
            const __m128 dz = _mm_sub_ps(_mm_loadu_ps(sz_arr + k), vaz);
            const __m128 r_sum = _mm_add_ps(_mm_loadu_ps(sr_arr + k), var);

            const __m128 d2 = _mm_add_ps(
              _mm_mul_ps(dx, dx),
              _mm_add_ps(_mm_mul_ps(dy, dy), _mm_mul_ps(dz, dz))
            );
            const __m128 r2 = _mm_mul_ps(r_sum, r_sum);
            uint32_t hit_mask = static_cast<uint32_t>(
              _mm_movemask_ps(_mm_cmple_ps(d2, r2))
            );

            const uint32_t rem = k_end - k;
            if (rem < 4u) hit_mask &= ((1u << rem) - 1u);

            while (hit_mask != 0) [[unlikely]] {
              const uint32_t lane =
                static_cast<uint32_t>(std::countr_zero(hit_mask));
              hit_mask &= (hit_mask - 1u);
              emit_candidate(k + lane);
            }
          }

#elif defined(__ARM_NEON) || defined(__aarch64__)
          const float32x4_t vax = vdupq_n_f32(ax);
          const float32x4_t vay = vdupq_n_f32(ay);
          const float32x4_t vaz = vdupq_n_f32(az);
          const float32x4_t var = vdupq_n_f32(a_rad);
          static constexpr eastl::array<uint32_t, 4> LANE_BITS = {
            1u, 2u, 4u, 8u
          };
          const uint32x4_t vbits = vld1q_u32(LANE_BITS.data());

          for (; k < k_end; k += 4) {
            const float32x4_t dx = vsubq_f32(vld1q_f32(sx_arr + k), vax);
            const float32x4_t dy = vsubq_f32(vld1q_f32(sy_arr + k), vay);
            const float32x4_t dz = vsubq_f32(vld1q_f32(sz_arr + k), vaz);
            const float32x4_t r_sum = vaddq_f32(vld1q_f32(sr_arr + k), var);

            float32x4_t d2 = vmulq_f32(dx, dx);
            d2 = vmlaq_f32(d2, dy, dy);
            d2 = vmlaq_f32(d2, dz, dz);
            const float32x4_t r2 = vmulq_f32(r_sum, r_sum);

            const uint32x4_t cmp = vcleq_f32(d2, r2);
            uint32_t hit_mask = vaddvq_u32(vandq_u32(cmp, vbits));

            const uint32_t rem = k_end - k;
            if (rem < 4u) hit_mask &= ((1u << rem) - 1u);

            while (hit_mask != 0) [[unlikely]] {
              const uint32_t lane =
                static_cast<uint32_t>(std::countr_zero(hit_mask));
              hit_mask &= (hit_mask - 1u);
              emit_candidate(k + lane);
            }
          }

#else
          for (; k < k_end; ++k) {
            const float r_sum = a_rad + sr_arr[k];
            const float rx = sx_arr[k] - ax;
            const float ry = sy_arr[k] - ay;
            const float rz = sz_arr[k] - az;
            if (
              std::abs(rx) > r_sum ||
              std::abs(ry) > r_sum ||
              std::abs(rz) > r_sum
            ) {
              continue;
            }
            if (rx * rx + ry * ry + rz * rz <= r_sum * r_sum) {
              emit_candidate(k);
            }
          }
#endif
        };
        for (usize i = j->start; i < j->end; ++i) {
          const uint64_t a_meta = smeta_arr[i];
          const uint16_t a_arch = static_cast<uint16_t>(a_meta >> 32);
          const uint64_t a_bit = 1ull << a_arch;
          const bool a_is_skipped = (j->skip_mask & a_bit) != 0;
          const uint64_t a_mask = interact_masks[a_arch];
          const float ax = sx_arr[i];
          const float ay = sy_arr[i];
          const float az = sz_arr[i];
          const float a_rad = sr_arr[i];
          const uint32_t a_row = static_cast<uint32_t>(a_meta);

          if (!a_is_skipped) {
            const float gx = ax * inv_cs;
            const float gy = ay * inv_cs;
            const float gz = az * inv_cs;
            const int32_t cx = fast_floor(gx);
            const int32_t cy = fast_floor(gy);
            const int32_t cz = fast_floor(gz);

            if (a_rad + j->grid->max_normal_radius_ <= half_cs) {
              const int32_t sx = ((gx - static_cast<float>(cx)) >= 0.5f) ? 1 : -1;
              const int32_t sy = ((gy - static_cast<float>(cy)) >= 0.5f) ? 1 : -1;
              const int32_t sz = ((gz - static_cast<float>(cz)) >= 0.5f) ? 1 : -1;

              const eastl::array<uint32_t, 2> mx = {
                part1by2(static_cast<uint32_t>(cx) & 0x3ffu),
                part1by2(static_cast<uint32_t>(cx + sx) & 0x3ffu)
              };
              const eastl::array<uint32_t, 2> my = {
                part1by2(static_cast<uint32_t>(cy) & 0x3ffu) << 1,
                part1by2(static_cast<uint32_t>(cy + sy) & 0x3ffu) << 1
              };
              const eastl::array<uint32_t, 2> mz = {
                part1by2(static_cast<uint32_t>(cz) & 0x3ffu) << 2,
                part1by2(static_cast<uint32_t>(cz + sz) & 0x3ffu) << 2
              };

              eastl::array<uint32_t, 8> oct_hashes{};
              for (uint32_t oct = 0; oct < 8; ++oct) {
                uint32_t m =
                  mx[oct & 1u] | my[(oct >> 1) & 1u] | mz[(oct >> 2) & 1u];
                m ^= (m >> 17);
                oct_hashes[oct] = m & mask;
                prefetch_l1(&buckets[oct_hashes[oct]]);
              }

              for (uint32_t oct = 0; oct < 8; ++oct) {
                const BucketSpan span = buckets[oct_hashes[oct]];
                if (span.count == 0) continue;

                const bool same_bucket =
                  (oct == 0) &&
                  (i >= span.offset) &&
                  (i < span.offset + span.count);
                test_bucket(
                  static_cast<uint32_t>(i),
                  ax,
                  ay,
                  az,
                  a_rad,
                  a_arch,
                  a_row,
                  a_mask,
                  span,
                  same_bucket,
                  true
                );
              }
            } else {
              const uint32_t max_dir =
                ((a_mask & j->skip_mask) != 0) ? 27u : 14u;
              for (uint32_t dir = 0; dir < max_dir; ++dir) {
                const uint32_t nh = hash_cell(
                  cx + ALL_OFFSETS[dir][0],
                  cy + ALL_OFFSETS[dir][1],
                  cz + ALL_OFFSETS[dir][2],
                  mask
                );
                const BucketSpan span = buckets[nh];
                if (span.count == 0) continue;

                const bool same_bucket =
                  (dir == 0) &&
                  (i >= span.offset) &&
                  (i < span.offset + span.count);
                test_bucket(
                  static_cast<uint32_t>(i),
                  ax,
                  ay,
                  az,
                  a_rad,
                  a_arch,
                  a_row,
                  a_mask,
                  span,
                  same_bucket,
                  dir < 14u
                );
              }
            }
          }

          for (usize li = 0; li < large_count; ++li) {
            const LargeProxy& b = large[li];
            if ((a_mask & (1ull << b.arch_idx)) == 0) continue;

            const float r_sum = a_rad + b.radius;
            const float rx = b.x - ax;
            const float ry = b.y - ay;
            const float rz = b.z - az;
            if (
              std::abs(rx) > r_sum ||
              std::abs(ry) > r_sum ||
              std::abs(rz) > r_sum
            ) {
              continue;
            }

            const float d2 = rx * rx + ry * ry + rz * rz;
            if (d2 <= r_sum * r_sum) {
              eval_pair(a_arch, b.arch_idx, a_row, b.row, d2, r_sum);
            }
          }
        }

        if (j->start == 0 && large_count > 1) {
          for (usize li = 0; li < large_count; ++li) {
            const LargeProxy& a = large[li];
            const uint64_t a_mask = interact_masks[a.arch_idx];
            for (usize lj = li + 1; lj < large_count; ++lj) {
              const LargeProxy& b = large[lj];
              if ((a_mask & (1ull << b.arch_idx)) == 0) continue;

              const float r_sum = a.radius + b.radius;
              const float rx = b.x - a.x;
              const float ry = b.y - a.y;
              const float rz = b.z - a.z;
              if (
                std::abs(rx) > r_sum ||
                std::abs(ry) > r_sum ||
                std::abs(rz) > r_sum
              ) {
                continue;
              }

              const float d2 = rx * rx + ry * ry + rz * rz;
              if (d2 <= r_sum * r_sum) {
                eval_pair(a.arch_idx, b.arch_idx, a.row, b.row, d2, r_sum);
              }
            }
          }
        }

        j->pending->fetch_sub(1, MEM_REL);
      };

      for (auto& jd : jobs) {
        if (!core::try_push_local_job(q, core::Job(run, &jd))) [[unlikely]] {
          run(&jd);
        }
      }
      core::notify_workers();
      while (pending.load(MEM_ACQ) > 0) {
        if (auto job = core::try_pop_local_job(q)) {
          job->execute();
        } else {
          core::cpu_pause();
        }
      }
    }

    float inv_cell_size_;
    float min_cell_size_;
    float cell_size_;
    float max_normal_radius_ = 0.0f;
    eastl::vector<LargeProxy> large_proxies_;
    eastl::vector<uint32_t> counts_;
    eastl::vector<uint32_t> cached_hashes_;
    eastl::vector<BucketSpan> buckets_;
    eastl::vector<float> sorted_x_;
    eastl::vector<float> sorted_y_;
    eastl::vector<float> sorted_z_;
    eastl::vector<float> sorted_r_;
    eastl::vector<uint64_t> sorted_meta_;
    GridTimingStats stats_{};
  };

} // export namespace ecs
