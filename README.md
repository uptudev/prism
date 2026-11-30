<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="https://raw.githubusercontent.com/uptudev/public_assets/refs/heads/main/prism/logo.png">
    <source media="(prefers-color-scheme: light)" srcset="https://raw.githubusercontent.com/uptudev/public_assets/refs/heads/main/prism/logo_light.png">
    <img alt="Prism logo" src="docs/assets/logo_light.png" width="600">
  </picture>
</p>

<div align="center">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-BSD--3--Clause-blue" alt="License" /></a>
  <a href="https://cppreference.com/cpp/20"><img src="https://img.shields.io/badge/C%2B%2B-20-blue?logo=cplusplus" alt="Standard" /></a>
  <a href="#roadmap--todos"><img src="https://img.shields.io/badge/status-experimental-orange" alt="Status" /></a>
</div>

___

**Prism** is a C++20 archetype-based Entity Component System that uses compile-time aggregate reflection to decompose plain C++ structs into Structure-of-Arrays (SoA) memory columns—re-synthesizing them into zero-copy register views during parallel system execution.

> **Status:** Early engine/ECS foundation — no renderer, windowing, or asset pipeline wired up yet.

![Prism ECS Compile-Time Aggregate Dispersion](https://raw.githubusercontent.com/uptudev/public_assets/refs/heads/main/prism/prism_reflection.svg)

## How It Works

Just as an optical prism splits white light into separate wavelengths, Prism splits composite Array-of-Structures (AoS) components into contiguous, SIMD-friendly field lanes at compile time—without macros, IDL files, or manual registration.

### 1. Compile-Time Aggregate Reflection (`generics`, `archetypes`)
When you define a plain aggregate struct such as `struct Position { float x, y, z; };`:
* **Arity Probing (`FieldCount<T>`)**: Uses C++20 SFINAE brace-initialization (`T{AnyField{}...}`) to deduce the exact number of fields at compile time, while guarding against nested aggregate brace-elision via `!std::is_aggregate_v`.
* **Structured-Binding Dispersion (`AggregateTraits<T, N>`)**: Unpacks fields via `auto& [a, b, c] = v` into `eastl::tie` reference tuples and deduces their underlying column types (`TupleToVectors`), generating parallel `eastl::vector` lanes (`x[0..N]`, `y[0..N]`, `z[0..N]`).
* **Zero-Byte Tag Components**: Empty tag structs (e.g., `struct DebugMarker {};` where `FieldCount<T> == 0`) specialize to `ComponentStorage<T, true>` and inherit privately inside `ArchetypeStorage` via Empty Base Optimization (EBO), occupying **0 bytes** in archetype tables.

### 2. Zero-Copy Register Synthesis (`view`, `system`)
During `Pipeline::run_par`, matching archetypes are partitioned into 16-entity-aligned `ChunkJob`s across the worker `ThreadPool`:
* **Restricted SIMD Lanes**: `ComponentStorage::with_ptrs` extracts raw `.data()` pointers tagged with `__restrict` and feeds them into `LOOP_IVDEP` inner loops for auto-vectorization.
* **On-the-Fly Views (`ecs::Ref<T>`)**: `make_ref(i, ptrs...)` binds `eastl::tie(ptrs[i]...)` directly in registers (or `Field&` for single-field components), allowing systems to unpack fields naturally (`auto& [x, y, z] = pos;`) with zero AoS marshalling or heap overhead.
* **Concept-Driven System Signatures**: `invoke_system` probes `SystemType::update` via C++20 `requires` clauses, automatically injecting optional `ecs::Commands` and `ecs::Entity` parameters only when requested by the system.

### 3. Lock-Free Commands & Compile-Time Back-References (`commands`, `refs`, `world`)
* **Per-Worker Command Buckets**: Worker threads record deferred `spawn`, `destroy`, and `bind_ref` operations into 64-byte cache-line-aligned thread-local buckets without locks, replaying them deterministically during `world.flush()`.
* **Member-Pointer Reflection (`EntityRef`)**: Calling `cmd.bind_ref<&Homing::target>(owner, target)` resolves the field's SoA column index at compile time by comparing `&(dummy.*MemberPtr)` against `AggregateTraits::to_tuple(dummy)`, baking a type-erased clearer into `BackRefTable` to eagerly invalidate references on target destruction.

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
