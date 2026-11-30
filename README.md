<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="https://raw.githubusercontent.com/uptudev/public_assets/refs/heads/main/prism/logo.png">
    <source media="(prefers-color-scheme: light)" srcset="https://raw.githubusercontent.com/uptudev/public_assets/refs/heads/main/prism/logo_light.png">
    <img alt="Prism ECS" src="docs/assets/logo_light.png" width="480">
  </picture>
</p>

# prism

[![License](https://img.shields.io/badge/license-BSD--3--Clause-blue)](LICENSE)
[![Standard](https://img.shields.io/badge/C%2B%2B-20-blue?logo=cplusplus)](https://cppreference.com)
[![Status](https://img.shields.io/badge/status-experimental-orange)](#roadmap--todos)

A data-oriented C++20 game engine prototype built from scratch around C++20 named modules, a Chase-Lev work-stealing thread pool, and an AVX2-vectorized Structure-of-Arrays (SoA) Entity Component System.

> **Status:** Early engine/ECS foundation — no renderer, windowing, or asset pipeline wired up yet.

## Highlights

- **C++20 Named Modules (`export module`):** Clean interface/implementation separation (`.cpp` module interfaces + `.cc` implementation units) with zero header-soup leakage.
- **SoA Archetype ECS (`ecs`):**
  - Compile-time aggregate reflection decomposes components into contiguous, `__restrict`-qualified field columns (`ComponentStorage<T>`).
  - Queries (`World::view<Cs...>`) chunk matching archetypes and auto-vectorize hot loops with AVX2 SIMD.
  - Compile-time static pipeline unrolling (`Pipeline::run_par` / `Pipeline::run_sync`) with optional `World&` and `Entity` parameter injection.
  - Lock-free per-worker deferred spawn/destroy arenas (`world.defer_spawn<T>()` / `world.defer_destroy()`) replayed on the main thread via `world.flush()`.
- **Work-Stealing Thread Pool (`core`):**
  - Per-worker cache-line-padded Chase-Lev deques (LIFO local pop for cache locality, FIFO work-stealing across peers) + external submission queue (`pool.run()`).
  - Hybrid sleep + busy-spin `FramePacer` (`timeBeginPeriod` + `sleep_for` + `_mm_pause` tail) targeting 300 FPS with clamped `dt`.
- **Allocation & Logging (`debug`, `snmalloc`, `EASTL`):**
  - Global `operator new` / `operator delete` overrides routing EASTL and standard allocations through `snmalloc`.
  - Allocation-free ANSI console logger (`std::to_chars` + 1 KiB ring/chunk buffer).

## Current Benchmark (`Release`, AVX2 + LTO)

Tested on **1,000,001 active entities** (1 `Player`, 500,000 `Enemy`, 500,000 `Bullet`) across 11 worker threads at 300 FPS (`3.33 ms` frame budget):

- **Parallel physics + recycling pass (`Pipeline::run_par`):** AVX2 block-vectorized movement integration + ~5,000 deferred bullet destroys and respawns per frame.
- **Main-thread command replay (`world.flush()`):** **~0.115 ms/frame** average across 500 frames (`2.5M` total entity destroy + spawn cycles).

## Building

Requires a C++20 compiler with named-module support (MSVC / Visual Studio 2022+ recommended on Windows) and CMake.

```powershell
# Configure and build in Release mode (required for AVX2 auto-vectorization and inlining)
cmake -B build -G "Visual Studio 17 2022"
cmake --build build --config Release

# Run the ECS stress test
.\build\Release\prism.exe
```

## Project Layout

```text
src/
├── main.cc                 # 1M-entity simulation & flush stress test
├── allocator.cc            # Global snmalloc overrides for EASTL / C++ runtime
├── core/
│   ├── aliases.cpp         # Primitive type & atomic/memory-order aliases
│   ├── clock.cpp / .cc     # FrameTimer & hybrid sleep/spin FramePacer
│   └── thread_pool.cpp/.cc # Chase-Lev work-stealing deque & ThreadPool
├── debug/
│   └── logger.cpp / .cc    # Allocation-free ANSI stderr logger
└── ecs/
    ├── generics.cpp        # Compile-time type lists & aggregate field reflection
    ├── entities.cpp / .cc  # Entity IDs & intrusive free-list EntityRegistry
    ├── archetypes.cpp      # SoA ComponentStorage<T> & Archetype<Cs...>
    ├── components.cpp      # Component structs & entity archetype tags
    ├── world.cpp           # World, View::par_each, & deferred spawn/destroy buckets
    ├── pipelines.cpp       # Static Pipeline::run_par / run_sync unroller
    └── system.cpp          # MovementSystem, BulletCleanupSystem, PhysicsSystems
```

## Roadmap / TODOs

### ECS & Core Engine
- [ ] **Batch `flush_spawn()` / `flush_destroy()`:** Group deferred spawns by target archetype to pre-reserve column capacity once per frame, and sort/compact `DestroyBucket` rows descending to minimize random cache misses during swap-and-pop.
- [ ] **Query filters (`With<...>`, `Without<...>`, `Changed<...>`):** Extend `View` matching beyond exact component presence to support exclusion filters and change detection.
- [ ] **Dynamic chunk sizing:** Scale `kTargetChunks` in `View::par_each` based on `pool.thread_count()` rather than a hardcoded constant (`128`), and guard against `jobs` exceeding `kMaxTotalChunks`.
- [ ] **System dependency / stage graph:** Allow grouping systems into parallelizable stages (read/write component access sets) instead of strictly serializing every system barrier in `Pipeline::run_par`.
- [ ] **Aggregate reflection > 4 fields:** Extend `AggregateTraits` (or generate via macro/pack) to support components with 5+ fields.

### Engine Subsystems & Data Layer
- [ ] **World resources / singletons (`World::resource<T>()`):** Typed global state (`InputState`, `TimeState`, `Camera`, `PhysicsConfig`) injectable into systems via `ecs::Res<T>` and `ecs::ResMut<T>`.
- [ ] **Event / message bus (`EventQueue<T>`):** Double-buffered, lock-free per-worker ring buffers flushed at frame boundaries (`CollisionEvent`, `DamageEvent`, `SpawnSoundEvent`) to decouple systems.
- [ ] **Handle-based asset manager:** Generational handle pool (`AssetHandle<Mesh>`, `AssetHandle<Texture>`) with background streaming jobs dispatched onto `ThreadPool`.
- [ ] **Deterministic PRNG & fixed-timestep accumulator:** Split `FramePacer` into a fixed-dt simulation step (e.g., `120 Hz`) and variable-dt render interpolation (`alpha`), paired with per-worker `xoshiro256**` RNG streams.

### Spatial, Audio & Platform
- [ ] **Broadphase spatial partitioning:** Flat, cache-friendly spatial hash grid or 2D/3D BVH rebuilt in parallel each physics step to avoid $O(N^2)$ collision checks.
- [ ] **Transform hierarchy (`Parent` / `Children` + `LocalToWorld`):** Depth-sorted or dirty-flagged transform propagation pass for attached hitboxes, weapons, and camera rigs.
- [ ] **Windowing & input layer:** Integrate SDL3.
- [ ] **Rendering backend:** Bring up a minimal Vulkan / D3D12 or WebGPU renderer driven by a `RenderSystem` querying `Position` + mesh/sprite components.
- [ ] **Audio engine (`miniaudio` / XAudio2):** Lock-free command queue fed by an `AudioSystem` querying positional emitters (`Position` + `AudioSource`).

### Tooling & Build
- [ ] **Debug telemetry & profiler overlay:** Frame-time histograms, per-system `Pipeline` timings, worker thread steal/pop metrics, and Dear ImGui integration.
- [ ] **Scene serialization & hot-reload:** Binary or JSON/TOML world snapshot loader/saver leveraging `AggregateTraits` reflection to serialize component columns directly.
- [X] **CMake default configuration:** Set `Release` as the default build configuration for multi-config generators so accidental `Debug` (`/Od`) builds don't tank frame times.
- [X] **Cross-platform parity:** Verify Linux/Clang C++20 module builds and replace MSVC-specific `[[msvc::forceinline]]` / `#pragma loop(ivdep)` pragmas with portable wrappers.

## License

This project is licensed under the **BSD 3-Clause License** — see the [LICENSE](LICENSE) file for details.
