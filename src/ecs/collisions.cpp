module;
#include <atomic>
#include <bit>
#include <cstdint>

#include <EABase/eabase.h>
#include <EASTL/algorithm.h>
#include <EASTL/array.h>
#include <EASTL/fixed_vector.h>
#include <EASTL/vector.h>
#include <tracy/Tracy.hpp>

#include "../core/macros.hpp"

#if defined(__x86_64__) || defined(_M_X64) || \
    defined(__i386__) || defined(_M_IX86)
  #include <immintrin.h>
#elif defined(__ARM_NEON) || defined(__aarch64__)
  #include <arm_neon.h>
#endif

module collisions;
import aliases;
import components;
import thread_pool;

namespace {

  void scan_radius_slice_simd(
    const float* __restrict r_ptr,
    uint32_t begin,
    uint32_t end,
    float cap,
    float& out_max_normal,
    bool& out_has_outlier
  ) noexcept {
    float max_norm = 0.0f;
    float max_raw = 0.0f;
    uint32_t i = begin;

#if defined(__AVX2__)
    const __m256 v_cap = _mm256_set1_ps(cap);
    __m256 v_max_norm = _mm256_setzero_ps();
    __m256 v_max_raw = _mm256_setzero_ps();

    for (; i + 8 <= end; i += 8) {
      __m256 v = _mm256_loadu_ps(r_ptr + i);
      v_max_raw = _mm256_max_ps(v_max_raw, v);
      __m256 mask = _mm256_cmp_ps(v, v_cap, _CMP_LE_OQ);
      __m256 clamped = _mm256_and_ps(v, mask);
      v_max_norm = _mm256_max_ps(v_max_norm, clamped);
    }

    alignas(32) eastl::array<float, 8> tmp_norm{};
    alignas(32) eastl::array<float, 8> tmp_raw{};
    _mm256_store_ps(tmp_norm.data(), v_max_norm);
    _mm256_store_ps(tmp_raw.data(), v_max_raw);
    for (int k = 0; k < 8; ++k) {
      max_norm = tmp_norm[k] > max_norm ? tmp_norm[k] : max_norm;
      max_raw = tmp_raw[k] > max_raw ? tmp_raw[k] : max_raw;
    }

#elif defined(__SSE2__) || defined(_M_X64)
    const __m128 v_cap = _mm_set1_ps(cap);
    __m128 v_max_norm = _mm_setzero_ps();
    __m128 v_max_raw = _mm_setzero_ps();

    for (; i + 4 <= end; i += 4) {
      __m128 v = _mm_loadu_ps(r_ptr + i);
      v_max_raw = _mm_max_ps(v_max_raw, v);
      __m128 mask = _mm_cmple_ps(v, v_cap);
      __m128 clamped = _mm_and_ps(v, mask);
      v_max_norm = _mm_max_ps(v_max_norm, clamped);
    }

    alignas(16) eastl::array<float, 4> tmp_norm{};
    alignas(16) eastl::array<float, 4> tmp_raw{};
    _mm_store_ps(tmp_norm.data(), v_max_norm);
    _mm_store_ps(tmp_raw.data(), v_max_raw);
    for (int k = 0; k < 4; ++k) {
      max_norm = tmp_norm[k] > max_norm ? tmp_norm[k] : max_norm;
      max_raw = tmp_raw[k] > max_raw ? tmp_raw[k] : max_raw;
    }

#elif defined(__ARM_NEON) || defined(__aarch64__)
    const float32x4_t v_cap = vdupq_n_f32(cap);
    const float32x4_t v_zero = vdupq_n_f32(0.0f);
    float32x4_t v_max_norm = v_zero;
    float32x4_t v_max_raw = v_zero;

    for (; i + 4 <= end; i += 4) {
      float32x4_t v = vld1q_f32(r_ptr + i);
      v_max_raw = vmaxq_f32(v_max_raw, v);
      uint32x4_t mask = vcleq_f32(v, v_cap);
      float32x4_t clamped = vbslq_f32(mask, v, v_zero);
      v_max_norm = vmaxq_f32(v_max_norm, clamped);
    }

    max_norm = eastl::max(max_norm, vmaxvq_f32(v_max_norm));
    max_raw = eastl::max(max_raw, vmaxvq_f32(v_max_raw));
#endif

    for (; i < end; ++i) {
      const float rad = r_ptr[i];
      max_raw = rad > max_raw ? rad : max_raw;
      const float masked = (rad <= cap) ? rad : 0.0f;
      max_norm = masked > max_norm ? masked : max_norm;
    }

    out_max_normal = max_norm > out_max_normal ? max_norm : out_max_normal;
    if (max_raw > cap) out_has_outlier = true;
  }

  template <typename JobVec, typename Fn>
  void dispatch_and_wait(
    core::JobQueue* q,
    JobVec& jobs,
    Fn run_fn,
    a_usize& pending
  ) {
    pending.store(jobs.size(), MEM_RLX);
    for (auto& jd : jobs) {
      if (!core::try_push_local_job(q, core::Job(run_fn, &jd))) [[unlikely]] {
        run_fn(&jd);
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

} // namespace
namespace ecs {

  SpatialGrid::SpatialGrid(float min_cell_size)
    : inv_cell_size_(1.0f / min_cell_size),
      min_cell_size_(min_cell_size),
      cell_size_(min_cell_size) {
    counts_.resize(MAX_TABLE_SIZE + 1, 0);
    buckets_.resize(MAX_TABLE_SIZE + 1, BucketSpan{0, 0});
  }

  void SpatialGrid::build_grid_impl(
    const ArchSpan* spans,
    usize span_count,
    usize total_n,
    usize worker_count,
    usize& out_normal_n,
    uint32_t& out_table_mask
  ) {
    ZoneScopedN("SpatialGrid::build");
    static_assert(
      sizeof(BoundingSphere) == sizeof(float),
      "BoundingSphere must be a tightly packed float for direct SIMD loads"
    );

    const usize num_slices =
      eastl::min<usize>(worker_count, eastl::max<usize>(1, total_n / 4096));
    const usize slice_len =
      align_up((total_n + num_slices - 1) / num_slices, 16);

    const uint32_t target_buckets = eastl::clamp<uint32_t>(
      static_cast<uint32_t>(std::bit_ceil(eastl::max<usize>(total_n, 1))),
      1u << MIN_TABLE_BITS,
      MAX_TABLE_SIZE
    );
    const uint32_t table_mask = target_buckets - 1u;

    cached_hashes_.resize(total_n);
    eastl::fill_n(counts_.data(), target_buckets + 1, 0u);

    struct SliceJob {
      SpatialGrid* grid;
      const ArchSpan* spans;
      usize span_count;
      usize start;
      usize end;
      uint32_t mask;
      float inv_cs;
      float local_max_radius;
      eastl::fixed_vector<LargeProxy, 32, true> local_large;
      a_usize* pending;
    };

    eastl::fixed_vector<SliceJob, MAX_WORKERS, true> slice_jobs;
    a_usize pending{0};
    for (usize s = 0; s < num_slices; ++s) {
      const usize start = s * slice_len;
      if (start >= total_n) break;
      slice_jobs.push_back(SliceJob{
        this,
        spans,
        span_count,
        start,
        eastl::min(start + slice_len, total_n),
        table_mask,
        inv_cell_size_,
        0.0f,
        {},
        &pending
      });
    }
    core::JobQueue* q = core::tls_local_queue;

    // 1. Parallel SIMD radius scan + L2-resident atomic histogram
    auto run_scan = +[](void* raw) {
      ZoneScopedN("Grid::Scan");
      auto* j = static_cast<SliceJob*>(raw);
      j->local_large.clear();
      float max_r = 0.0f;
      uint32_t* __restrict counts = j->grid->counts_.data();
      uint32_t* __restrict hashes = j->grid->cached_hashes_.data();
      const float inv_cs = j->inv_cs;
      const uint32_t mask = j->mask;

      for (usize si = 0; si < j->span_count; ++si) {
        const ArchSpan& sp = j->spans[si];
        const usize sp_end = sp.base_offset + sp.count;
        if (sp_end <= j->start || sp.base_offset >= j->end) continue;

        const uint32_t r_begin = static_cast<uint32_t>(
          eastl::max(j->start, sp.base_offset) - sp.base_offset
        );
        const uint32_t r_end = static_cast<uint32_t>(
          eastl::min(j->end, sp_end) - sp.base_offset
        );

        bool has_outlier = false;
        scan_radius_slice_simd(
          reinterpret_cast<const float*>(sp.pr),
          r_begin,
          r_end,
          LARGE_RADIUS_CAP,
          max_r,
          has_outlier
        );

        for (uint32_t r = r_begin; r < r_end; ++r) {
          const float rad = sp.pr[r].radius;
          if (rad > LARGE_RADIUS_CAP) [[unlikely]] {
            hashes[sp.base_offset + r] = UINT32_MAX;
            j->local_large.push_back(
              LargeProxy{sp.px[r], sp.py[r], sp.pz[r], rad, r, sp.arch_idx}
            );
            continue;
          }
          const uint32_t h =
            hash_pos(sp.px[r], sp.py[r], sp.pz[r], inv_cs, mask);
          hashes[sp.base_offset + r] = h;
          std::atomic_ref<uint32_t>(counts[h]).fetch_add(1, MEM_RLX);
        }
      }
      j->local_max_radius = max_r;
      j->pending->fetch_sub(1, MEM_REL);
    };
    dispatch_and_wait(q, slice_jobs, run_scan, pending);
    // 2. Finalize cell_size_ & merge outliers (re-hash only if cell_size_ changed)
    float global_max_r = 0.0f;
    large_proxies_.clear();
    for (const auto& sj : slice_jobs) {
      global_max_r = eastl::max(global_max_r, sj.local_max_radius);
      large_proxies_.insert(
        large_proxies_.end(),
        sj.local_large.begin(),
        sj.local_large.end()
      );
    }
    max_normal_radius_ = global_max_r;

    const float new_cell_size = eastl::clamp(
      2.0f * global_max_r,
      min_cell_size_,
      2.0f * LARGE_RADIUS_CAP
    );
    const usize normal_n = total_n - large_proxies_.size();
    sorted_x_.resize(normal_n + 8);
    sorted_y_.resize(normal_n + 8);
    sorted_z_.resize(normal_n + 8);
    sorted_r_.resize(normal_n + 8);
    sorted_meta_.resize(normal_n);
    for (usize p = 0; p < 8; ++p) {
      sorted_x_[normal_n + p] = 1e30f;
      sorted_y_[normal_n + p] = 1e30f;
      sorted_z_[normal_n + p] = 1e30f;
      sorted_r_[normal_n + p] = 0.0f;
    }

    if (new_cell_size != cell_size_) [[unlikely]] {
      cell_size_ = new_cell_size;
      inv_cell_size_ = 1.0f / cell_size_;
      eastl::fill_n(counts_.data(), target_buckets + 1, 0u);
      for (auto& sj : slice_jobs) sj.inv_cs = inv_cell_size_;
      dispatch_and_wait(q, slice_jobs, run_scan, pending);
      large_proxies_.clear();
      for (const auto& sj : slice_jobs) {
        large_proxies_.insert(
          large_proxies_.end(),
          sj.local_large.begin(),
          sj.local_large.end()
        );
      }
    }

    // 3. Fast linear prefix sum over L2-resident counts_
    uint32_t running = 0;
    for (uint32_t b = 0; b < target_buckets; ++b) {
      buckets_[b] = BucketSpan{running, 0};
      running += counts_[b];
    }
    buckets_[target_buckets] = BucketSpan{running, 0};

    // 4. Parallel direct scatter into sorted_
    auto run_scatter = +[](void* raw) {
      ZoneScopedN("Grid::Scatter");
      auto* j = static_cast<SliceJob*>(raw);
      BucketSpan* __restrict buckets = j->grid->buckets_.data();
      const uint32_t* __restrict hashes = j->grid->cached_hashes_.data();
      float* __restrict dst_x = j->grid->sorted_x_.data();
      float* __restrict dst_y = j->grid->sorted_y_.data();
      float* __restrict dst_z = j->grid->sorted_z_.data();
      float* __restrict dst_r = j->grid->sorted_r_.data();
      uint64_t* __restrict dst_meta = j->grid->sorted_meta_.data();

      for (usize si = 0; si < j->span_count; ++si) {
        const ArchSpan& sp = j->spans[si];
        const usize sp_end = sp.base_offset + sp.count;
        if (sp_end <= j->start || sp.base_offset >= j->end) continue;

        const uint32_t r_begin = static_cast<uint32_t>(
          eastl::max(j->start, sp.base_offset) - sp.base_offset
        );
        const uint32_t r_end = static_cast<uint32_t>(
          eastl::min(j->end, sp_end) - sp.base_offset
        );

        for (uint32_t r = r_begin; r < r_end; ++r) {
          const uint32_t h = hashes[sp.base_offset + r];
          if (h == UINT32_MAX) [[unlikely]] continue;
          const uint32_t local_idx =
            std::atomic_ref<uint32_t>(buckets[h].count).fetch_add(1, MEM_RLX);
          const uint32_t dst_idx = buckets[h].offset + local_idx;
          dst_x[dst_idx] = sp.px[r];
          dst_y[dst_idx] = sp.py[r];
          dst_z[dst_idx] = sp.pz[r];
          dst_r[dst_idx] = sp.pr[r].radius;
          dst_meta[dst_idx] =
            (static_cast<uint64_t>(sp.arch_idx) << 32) |
            static_cast<uint64_t>(r);
        }
      }
      j->pending->fetch_sub(1, MEM_REL);
    };
    dispatch_and_wait(q, slice_jobs, run_scatter, pending);

    out_normal_n = normal_n;
    out_table_mask = table_mask;
  }

} // namespace ecs
