module;
#include "EABase/eabase.h"
#include "EASTL/array.h"
#include "EASTL/fixed_vector.h"
#include "EASTL/tuple.h"
#include "EASTL/vector.h"
#include "../core/macros.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <numeric>
#include <type_traits>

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

  struct ContactInfo {
    float dist_sq, r_sum;
  };

  template <typename ArchList, typename ReqList>
  struct HasAllFromList;

  template <typename ArchList, typename... Cs>
  struct HasAllFromList<ArchList, gen::List<Cs...>> {
    static constexpr bool value = gen::HasAllComponents<ArchList, Cs...>;
  };

  template <typename ArchList, typename ReqList>
  inline constexpr bool has_all_from_list_v = HasAllFromList<ArchList, ReqList>::value;

  struct UnsortedProxy {
    float x, y, z;
    uint32_t row;
    uint32_t cell_hash;
    uint16_t arch_idx;
  };

  struct SortedProxy {
    float x, y, z;
    uint32_t row;
    uint16_t arch_idx;
  };


  class CollisionPipeline {
  public:
    template <typename RuleList, typename WorldType>
    static consteval auto build_interaction_masks() noexcept {
      using ArchTuple = typename WorldType::ArchetypeTuple;
      constexpr usize K = std::tuple_size_v<ArchTuple>;
      eastl::array<uint64_t, K> masks{};
      if constexpr (!std::is_void_v<RuleList>) {
        [&]<typename... Rules>(gen::List<Rules...>) {
          auto add_rule = [&]<typename R>() {
            [&]<usize... Is>(std::index_sequence<Is...>) {
              ([&]<usize I>(std::integral_constant<usize, I>) {
                using ArchA = eastl::tuple_element_t<I, ArchTuple>;
                [&]<usize... Js>(std::index_sequence<Js...>) {
                  ([&]<usize J>(std::integral_constant<usize, J>) {
                    using ArchB = eastl::tuple_element_t<J, ArchTuple>;
                    constexpr bool ab =
                      has_all_from_list_v<typename ArchA::Components, typename R::SelfRead> &&
                      has_all_from_list_v<typename ArchB::Components, typename R::OtherRead> &&
                      gen::Contains<typename R::SelfAccum, typename ArchA::Components>::value &&
                      gen::Contains<typename R::OtherAccum, typename ArchB::Components>::value;
                    if constexpr (ab) {
                      masks[I] |= (1ull << J);
                      masks[J] |= (1ull << I);
                    }
                  }(std::integral_constant<usize, Js>{}), ...);
                }(std::make_index_sequence<K>());
              }(std::integral_constant<usize, Is>{}), ...);
            }(std::make_index_sequence<K>());
          };
          (add_rule.template operator()<Rules>(), ...);
        }(RuleList{});
      } else {
        for (usize i = 0; i < K; ++i) masks[i] = ~0ull;
      }
      return masks;
    }

    template <typename RuleList, typename WorldType>
    static void accumulate(WorldType& world) {
      [&]<typename... Rules>(gen::List<Rules...>) {
        (accumulate_rule<Rules>(world), ...);
      }(RuleList{});
    }

    template <typename RuleList, typename WorldType>
    static void resolve_par(WorldType& world, float dt) {
      [&]<typename... Rules>(gen::List<Rules...>) {
        (resolve_rule<Rules>(world, dt), ...);
      }(RuleList{});
    }

  private:
    template <typename Rule, typename WorldType, usize I, usize J>
    static consteval auto make_eval_cell() noexcept {
      using ArchTuple = typename WorldType::ArchetypeTuple;
      using EvalFn = void(*)(WorldType&, const ContactInfo&, uint32_t, uint32_t);
      using ArchA = eastl::tuple_element_t<I, ArchTuple>;
      using ArchB = eastl::tuple_element_t<J, ArchTuple>;
      using SelfRead = typename Rule::SelfRead;
      using OtherRead = typename Rule::OtherRead;
      using SelfAccum = typename Rule::SelfAccum;
      using OtherAccum = typename Rule::OtherAccum;

      if constexpr (has_all_from_list_v<typename ArchA::Components, SelfRead> &&
                    has_all_from_list_v<typename ArchB::Components, OtherRead> &&
                    gen::Contains<SelfAccum, typename ArchA::Components>::value &&
                    gen::Contains<OtherAccum, typename ArchB::Components>::value) {
        return static_cast<EvalFn>(+[](WorldType& w, const ContactInfo& c, uint32_t ra, uint32_t rb) {
          auto& a = w.template get_archetype<ArchA>();
          auto& b = w.template get_archetype<ArchB>();
          [&]<typename... SCs, typename... OCs>(gen::List<SCs...>, gen::List<OCs...>) {
            Rule::evaluate(c, a.template get_row<SCs>().get(ra)..., b.template get_row<OCs>().get(rb)...,
                           a.template get_row<SelfAccum>().get(ra), b.template get_row<OtherAccum>().get(rb));
          }(SelfRead{}, OtherRead{});
        });
      } else {
        return static_cast<EvalFn>(nullptr);
      }
    }

    template <typename Rule, typename WorldType>
    static void accumulate_rule(WorldType& world) {
      using ArchTuple = typename WorldType::ArchetypeTuple;
      constexpr usize K = std::tuple_size_v<ArchTuple>;
      using EvalFn = void(*)(WorldType&, const ContactInfo&, uint32_t, uint32_t);
      using SelfRead = typename Rule::SelfRead;
      using OtherRead = typename Rule::OtherRead;
      using SelfAccum = typename Rule::SelfAccum;
      using OtherAccum = typename Rule::OtherAccum;

      static constexpr auto kTable = []<usize... Is>(std::index_sequence<Is...>) {
        return eastl::array<eastl::array<EvalFn, K>, K>{
          []<usize I, usize... Js>(std::integral_constant<usize, I>, std::index_sequence<Js...>) {
            return eastl::array<EvalFn, K>{ make_eval_cell<Rule, WorldType, I, Js>()... };
          }(std::integral_constant<usize, Is>{}, std::make_index_sequence<K>{})...
        };
      }(std::make_index_sequence<K>());

      constexpr bool kAsymmetric = !std::is_same_v<SelfRead, OtherRead> || !std::is_same_v<SelfAccum, OtherAccum>;

      world.for_each_collision_bucket([&](const CollisionBucket& bucket) {
        for (const CollisionPair& p : bucket.pairs) {
          const ContactInfo info{p.dist_sq, p.r_sum};
          if (auto fn = kTable[p.arch_a][p.arch_b]) fn(world, info, p.row_a, p.row_b);
          if constexpr (kAsymmetric) {
            if (auto fn = kTable[p.arch_b][p.arch_a]) fn(world, info, p.row_b, p.row_a);
          }
        }
      });
    }

    template <typename Rule, typename WorldType>
    static void resolve_rule(WorldType& world, float dt) {
      if constexpr (requires { typename Rule::SelfApply; }) {
        [&]<typename... Cs>(gen::List<Cs...>) {
          world.template view<Cs..., typename Rule::SelfAccum>().template par_each<typename Rule::SelfApply>(dt);
        }(typename Rule::SelfApply::Components{});
      }
      if constexpr (requires { typename Rule::OtherApply; }) {
        [&]<typename... Cs>(gen::List<Cs...>) {
          world.template view<Cs..., typename Rule::OtherAccum>().template par_each<typename Rule::OtherApply>(dt);
        }(typename Rule::OtherApply::Components{});
      }
    }
  };

  struct MortonProxy {
    uint32_t morton;
    float x, y, z;
    uint32_t row;
    uint16_t arch_idx;
  };

  struct GridTimingStats {
    double build_ms = 0.0;
    double query_ms = 0.0;
    uint64_t frames = 0;
  };

  class SpatialGrid {
  public:
    static constexpr uint32_t kMinTableBits = 14; // 16,384 buckets (192 KB)
    static constexpr uint32_t kMaxTableBits = 20; // 1,048,576 buckets (12 MB)
    static constexpr uint32_t kMaxTableSize = 1u << kMaxTableBits;
    static constexpr usize kMaxWorkers = core::kMaxThreads + 1;

    struct BucketSpan { uint32_t offset; uint32_t count; };

    explicit SpatialGrid(float cell_size = 2.0f) : inv_cell_size_(1.0f / cell_size) {
      counts_.resize(kMaxTableSize + 1, 0);
      buckets_.resize(kMaxTableSize + 1, BucketSpan{0, 0});
    }

    const GridTimingStats& timing_stats() const noexcept { return stats_; }

    template <typename RuleList = void, typename WorldType>
    void rebuild_and_query(WorldType& world) {
      const auto t0 = std::chrono::steady_clock::now();
      world.for_each_collision_bucket([](CollisionBucket& b) { b.pairs.clear(); });

      eastl::fixed_vector<ArchSpan, 64, true> spans;
      usize total_n = 0;
      uint16_t arch_idx = 0;
      uint64_t live_arch_mask = 0;

      eastl::apply([&](auto&... archs) {
        auto inspect = [&](auto& arch) {
          using Arch = std::decay_t<decltype(arch)>;
          if constexpr (gen::HasAllComponents<typename Arch::Components, Position, BoundingSphere>) {
            const uint32_t n = static_cast<uint32_t>(arch.count);
            if (n > 0) {
              auto [px, py, pz] = arch.template get_row<Position>().span();
              auto [pr] = arch.template get_row<BoundingSphere>().span();
              spans.push_back(ArchSpan{
                arch.get_entities().data(), px, py, pz, pr, total_n, n, arch_idx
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

      // Dynamically size hash table to next power-of-2 of entity count (clamped to [16k, 1M])
      const uint32_t target_buckets = std::clamp<uint32_t>(
        static_cast<uint32_t>(std::bit_ceil(total_n)),
        1u << kMinTableBits,
        kMaxTableSize
      );
      const uint32_t table_mask = target_buckets - 1u;

      unsorted_.resize(total_n);
      sorted_.resize(total_n);
      std::memset(counts_.data(), 0, (target_buckets + 1) * sizeof(uint32_t));

      const usize num_slices = std::min<usize>(world.worker_count(), std::max<usize>(1, total_n / 4096));
      const usize slice_len = align_up((total_n + num_slices - 1) / num_slices, 16);

      struct SliceJob {
        SpatialGrid* grid;
        const ArchSpan* spans;
        usize span_count;
        usize start;
        usize end;
        uint32_t mask;
        a_usize* pending;
      };

      eastl::fixed_vector<SliceJob, kMaxWorkers, true> slice_jobs;
      a_usize pending{0};
      for (usize s = 0; s < num_slices; ++s) {
        const usize start = s * slice_len;
        if (start >= total_n) break;
        slice_jobs.push_back(SliceJob{this, spans.data(), spans.size(), start, std::min(start + slice_len, total_n), table_mask, &pending});
      }
      core::JobQueue* q = core::tls_local_queue;

      auto run_gather = +[](void* raw) {
        auto* j = static_cast<SliceJob*>(raw);
        uint32_t* __restrict counts = j->grid->counts_.data();
        UnsortedProxy* __restrict dst = j->grid->unsorted_.data();
        const float inv_cs = j->grid->inv_cell_size_;
        const uint32_t mask = j->mask;

        for (usize si = 0; si < j->span_count; ++si) {
          const ArchSpan& sp = j->spans[si];
          const usize sp_end = sp.base_offset + sp.count;
          if (sp_end <= j->start || sp.base_offset >= j->end) continue;

          const uint32_t r_begin = static_cast<uint32_t>(std::max(j->start, sp.base_offset) - sp.base_offset);
          const uint32_t r_end   = static_cast<uint32_t>(std::min(j->end, sp_end) - sp.base_offset);

          for (uint32_t r = r_begin; r < r_end; ++r) {
            const uint32_t h = hash_pos(sp.px[r], sp.py[r], sp.pz[r], inv_cs, mask);
            dst[sp.base_offset + r] = UnsortedProxy{sp.px[r], sp.py[r], sp.pz[r], r, h, sp.arch_idx};
            std::atomic_ref<uint32_t>(counts[h]).fetch_add(1, mem_rlx);
          }
        }
        j->pending->fetch_sub(1, mem_rel);
      };
      dispatch_and_wait(q, slice_jobs, run_gather, pending);

      uint32_t running = 0;
      for (uint32_t b = 0; b < target_buckets; ++b) {
        buckets_[b] = BucketSpan{running, 0};
        running += counts_[b];
      }
      buckets_[target_buckets] = BucketSpan{running, 0};

      auto run_scatter = +[](void* raw) {
        auto* j = static_cast<SliceJob*>(raw);
        BucketSpan* __restrict buckets = j->grid->buckets_.data();
        const UnsortedProxy* __restrict src = j->grid->unsorted_.data();
        SortedProxy* __restrict dst = j->grid->sorted_.data();

        for (usize i = j->start; i < j->end; ++i) {
          const UnsortedProxy& p = src[i];
          BucketSpan& b = buckets[p.cell_hash];
          const uint32_t local_idx = std::atomic_ref<uint32_t>(b.count).fetch_add(1, mem_rlx);
          dst[b.offset + local_idx] = SortedProxy{p.x, p.y, p.z, p.row, p.arch_idx};
        }
        j->pending->fetch_sub(1, mem_rel);
      };
      dispatch_and_wait(q, slice_jobs, run_scatter, pending);

      const auto t1 = std::chrono::steady_clock::now();
      query_parallel<RuleList>(world, total_n, table_mask, live_arch_mask, spans.data(), spans.size());
      const auto t2 = std::chrono::steady_clock::now();

      stats_.build_ms += std::chrono::duration<double, std::milli>(t1 - t0).count();
      stats_.query_ms += std::chrono::duration<double, std::milli>(t2 - t1).count();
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

    static EA_FORCE_INLINE int32_t fast_floor(float x) noexcept {
      int32_t i = static_cast<int32_t>(x);
      return i - (x < static_cast<float>(i));
    }

    static EA_FORCE_INLINE uint32_t part1by2(uint32_t n) noexcept {
      n &= 0x000003ffu;
      n = (n ^ (n << 16)) & 0xff0000ffu;
      n = (n ^ (n <<  8)) & 0x0300f00fu;
      n = (n ^ (n <<  4)) & 0x030c30c3u;
      n = (n ^ (n <<  2)) & 0x09249249u;
      return n;
    }

    static EA_FORCE_INLINE uint32_t hash_cell(int32_t cx, int32_t cy, int32_t cz, uint32_t mask) noexcept {
      const uint32_t ux = static_cast<uint32_t>(cx) & 127u;
      const uint32_t uy = static_cast<uint32_t>(cy) & 127u;
      const uint32_t uz = static_cast<uint32_t>(cz) & 63u;
      return (part1by2(ux) | (part1by2(uy) << 1) | (part1by2(uz) << 2)) & mask;
    }

    static EA_FORCE_INLINE uint32_t hash_pos(float x, float y, float z, float inv_cs, uint32_t mask) noexcept {
      return hash_cell(fast_floor(x * inv_cs), fast_floor(y * inv_cs), fast_floor(z * inv_cs), mask);
    }

    template <typename JobVec, typename Fn>
    static void dispatch_and_wait(core::JobQueue* q, JobVec& jobs, Fn run_fn, a_usize& pending) {
      pending.store(jobs.size(), mem_rlx);
      for (auto& jd : jobs) {
        if (!core::try_push_local_job(q, core::Job(run_fn, &jd))) [[unlikely]] run_fn(&jd);
      }
      core::notify_workers();
      while (pending.load(mem_acq) > 0) {
        if (auto job = core::try_pop_local_job(q)) job->execute();
        else core::cpu_pause();
      }
    }

    template <typename RuleList, typename WorldType>
    void query_parallel(WorldType& world, usize n, uint32_t table_mask, uint64_t live_arch_mask, const ArchSpan* spans, usize span_count) {
      struct QueryJob {
        const SpatialGrid* grid;
        WorldType* world;
        usize start, end;
        uint32_t mask;
        uint64_t live_mask;
        uint64_t skip_mask;
        const ArchSpan* spans;
        usize span_count;
        a_usize* pending;
      };

      const auto base_masks = CollisionPipeline::build_interaction_masks<RuleList, WorldType>();
      uint32_t arch_counts[64]{};
      for (usize si = 0; si < span_count; ++si) arch_counts[spans[si].arch_idx] = spans[si].count;

      uint64_t skip_query_mask = 0;
      for (usize i = 0; i < base_masks.size(); ++i) {
        const uint64_t m = base_masks[i] & live_arch_mask;
        if (m == 0) { skip_query_mask |= (1ull << i); continue; }
        if ((m & (1ull << i)) == 0) {
          bool all_partners_smaller = true;
          for (usize j = 0; j < base_masks.size(); ++j) {
            if ((m & (1ull << j)) != 0) {
              if (arch_counts[j] > arch_counts[i] || (arch_counts[j] == arch_counts[i] && j < i)) {
                all_partners_smaller = false;
                break;
              }
            }
          }
          if (all_partners_smaller) skip_query_mask |= (1ull << i);
        }
      }

      const usize chunk = std::max<usize>(64, align_up((n + 127) / 128, 16));
      eastl::fixed_vector<QueryJob, 1024, true> jobs;
      a_usize pending{0};

      for (usize s = 0; s < n; s += chunk) {
        jobs.push_back(QueryJob{this, &world, s, std::min(s + chunk, n), table_mask, live_arch_mask, skip_query_mask, spans, span_count, &pending});
      }
      pending.store(jobs.size(), mem_rlx);
      core::JobQueue* q = core::tls_local_queue;

      static constexpr int32_t kAllOffsets[27][3] = {
        {0, 0, 0}, {1, 0, 0}, {-1, 1, 0}, {0, 1, 0}, {1, 1, 0},
        {-1, -1, 1}, {0, -1, 1}, {1, -1, 1},
        {-1, 0, 1}, {0, 0, 1}, {1, 0, 1},
        {-1, 1, 1}, {0, 1, 1}, {1, 1, 1},
        {-1, 0, 0}, {1, -1, 0}, {0, -1, 0}, {-1, -1, 0},
        {-1, -1, -1}, {0, -1, -1}, {1, -1, -1},
        {-1, 0, -1}, {0, 0, -1}, {1, 0, -1},
        {-1, 1, -1}, {0, 1, -1}, {1, 1, -1}
      };

      auto run = +[](void* raw) {
        auto* j = static_cast<QueryJob*>(raw);
        auto& out = j->world->collision_bucket().pairs;
        const SortedProxy* __restrict proxies = j->grid->sorted_.data();
        const BucketSpan* __restrict buckets = j->grid->buckets_.data();
        const float inv_cs = j->grid->inv_cell_size_;
        const uint32_t mask = j->mask;

        const auto base_masks = CollisionPipeline::build_interaction_masks<RuleList, WorldType>();
        eastl::array<uint64_t, base_masks.size()> interact_masks{};
        for (usize m = 0; m < base_masks.size(); ++m) interact_masks[m] = base_masks[m] & j->live_mask;

        const Entity* arch_ents[64]{};
        const BoundingSphere* arch_radii[64]{};
        for (usize si = 0; si < j->span_count; ++si) {
          const ArchSpan& sp = j->spans[si];
          arch_ents[sp.arch_idx] = sp.ents;
          arch_radii[sp.arch_idx] = sp.pr;
        }

        for (usize i = j->start; i < j->end; ++i) {
          const SortedProxy& a = proxies[i];
          if ((j->skip_mask & (1ull << a.arch_idx)) != 0) continue;

          const uint64_t a_mask = interact_masks[a.arch_idx];
          const float a_rad = arch_radii[a.arch_idx][a.row].radius;
          const int32_t cx = fast_floor(a.x * inv_cs);
          const int32_t cy = fast_floor(a.y * inv_cs);
          const int32_t cz = fast_floor(a.z * inv_cs);

          for (uint32_t dir = 0; dir < 27; ++dir) {
            const uint32_t nh = hash_cell(cx + kAllOffsets[dir][0], cy + kAllOffsets[dir][1], cz + kAllOffsets[dir][2], mask);
            const BucketSpan span = buckets[nh];
            if (span.count == 0) continue;

            const uint32_t k_end = span.offset + span.count;
            const bool same_bucket = (dir == 0) && (i >= span.offset) && (i < k_end);

            for (uint32_t k = span.offset; k < k_end; ++k) {
              const SortedProxy& b = proxies[k];
              const uint64_t b_bit = 1ull << b.arch_idx;
              if ((a_mask & b_bit) == 0) continue;

              const bool b_is_skipped = (j->skip_mask & b_bit) != 0;
              if (!b_is_skipped) {
                if (dir >= 14) continue;
                if (same_bucket && k <= i) continue;
              }

              const float r_sum = a_rad + arch_radii[b.arch_idx][b.row].radius;
              const float rx = b.x - a.x, ry = b.y - a.y, rz = b.z - a.z;
              if (std::abs(rx) > r_sum || std::abs(ry) > r_sum || std::abs(rz) > r_sum) continue;

              const float d2 = rx * rx + ry * ry + rz * rz;
              if (d2 <= r_sum * r_sum) {
                out.push_back(CollisionPair{
                  arch_ents[a.arch_idx][a.row], arch_ents[b.arch_idx][b.row],
                  a.arch_idx, b.arch_idx, a.row, b.row, d2, r_sum
                });
              }
            }
          }
        }
        j->pending->fetch_sub(1, mem_rel);
      };

      for (auto& jd : jobs) if (!core::try_push_local_job(q, core::Job(run, &jd))) [[unlikely]] run(&jd);
      core::notify_workers();
      while (pending.load(mem_acq) > 0) {
        if (auto job = core::try_pop_local_job(q)) job->execute(); else core::cpu_pause();
      }
    }

    float inv_cell_size_;
    eastl::vector<uint32_t> counts_;
    eastl::vector<BucketSpan> buckets_;
    eastl::vector<UnsortedProxy> unsorted_;
    eastl::vector<SortedProxy> sorted_;
    GridTimingStats stats_{};
  };


} // namespace ecs
