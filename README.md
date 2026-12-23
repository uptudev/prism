<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="https://raw.githubusercontent.com/uptudev/public_assets/refs/heads/main/prism/logo.png">
    <source media="(prefers-color-scheme: light)" srcset="https://raw.githubusercontent.com/uptudev/public_assets/refs/heads/main/prism/logo_light.png">
    <img alt="Prism logo" src="docs/assets/logo_light.png" width="600">
  </picture>
</p>

<div align="center">
  <a href="LICENSE"><img src="https://img.shields.io/github/license/uptudev/prism?style=flat-square" alt="License" /></a>
  <a href="https://cppreference.com/cpp/20"><img src="https://img.shields.io/badge/Standard-C%2B%2B20-00599C?style=flat-square&logo=cplusplus&logoColor=white" alt="C++20 Standard" /></a>
  <a href="#roadmap--todos"><img src="https://img.shields.io/badge/status-ECS_core_done-purple?style=flat-square" alt="Status" /></a>
  <a href="#roadmap--todos"><img src="https://img.shields.io/github/repo-size/uptudev/prism?style=flat-square&color=f92672" alt="Repository size" /></a>
  <a href="https://github.com/uptudev/prism/tree/main"><img
src="https://img.shields.io/endpoint?url=https://tokei.kojix2.net/badge/github/uptudev/prism/lines&style=flat-square" alt="Lines of code" /></a>
</div>

___

**Prism** is a C++20 archetype-based Entity Component System game framework built 
for data-oriented simulation. It lets you write gameplay data and logic using plain 
C++ structs while automatically storing everything in contiguous, SIMD-friendly 
Structure-of-Arrays (SoA) tables, scheduling non-conflicting systems into parallel 
stages, and running across a Chase-Lev work-stealing thread pool.

> **Status:** Early ECS-based engine — ECS core, spatial broadphase, events, resources, 
> fixed-timestep PRNG, asset streaming, and rendering complete; audio next.


## Contents

- [Overview](#overview)
- [Quick Example](#quick-example)
  - [1. Define Components & Entity Archetypes](#1-define-components--entity-archetypes)
  - [2. Write Stateless Systems](#2-write-stateless-systems)
  - [3. Build a World & Step the Simulation](#3-build-a-world--step-the-simulation)
- [Under the Hood](#under-the-hood)
  - [Compile-Time Aggregate Reflection (`generics`, `archetypes`)](#compile-time-aggregate-reflection-generics-archetypes)
  - [Stage Graph & Zero-Copy SIMD Views (`view`, `pipelines`)](#stage-graph--zero-copy-simd-views-view-pipelines)
  - [Events, Commands & Eager References (`events`, `commands`, `refs`, `world`)](#events-commands--eager-references-events-commands-refs-world)
  - [Parallel Spatial Broadphase (`collisions`)](#parallel-spatial-broadphase-collisions)
- [Building](#building)
- [Project Layout](#project-layout)
- [Roadmap / TODOs](#roadmap--todos)
  - [ECS & Core Engine](#ecs--core-engine)
  - [Engine Subsystems & Data Layer](#engine-subsystems--data-layer)
  - [Spatial, Audio & Platform](#spatial-audio--platform)
  - [Tooling & Build](#tooling--build)
- [License](#license)

## Overview

In Prism, entities, components, and systems are defined without runtime registration 
or virtual dispatch:

* **Components & Archetypes:** Plain aggregate structs (up to 32 fields) or 0-byte 
tag structs grouped into immutable compile-time `Archetype` tables. Prism reflects 
fields into separate SoA columns for AVX2/SSE/NEON vectorization.
* **Stateless Systems & Stage Graph:** Systems declare queried components (`WITH`), 
filters (`With<...>`, `Without<...>`), read/write access sets (`READS`, `WRITES`), 
and event channels (`READS_EVENT`, `WRITES_EVENT`). `Pipeline::run_par` packs 
non-conflicting systems into shared parallel stages at compile time.
* **Resources & Double-Buffered Events:** `World::resource<T>()` provides O(1) 
singleton storage injected via `ecs::Res<T>` and `ecs::ResMut<T>`. `EventQueue<T>` 
gives every worker a cache-line-isolated write buffer swapped at `world.flush()`.
* **Deferred Commands & Eager References:** `ecs::Commands` routes deferred `spawn`, 
`destroy`, and `bind_ref` operations through `EventQueue`s, flushing in batch 
while clearing `ecs::EntityRef` fields via `BackRefTable` when targets die.
* **NVI Runtime Boundaries & EASTL-First:** Runtime engine subsystems (`Window`, 
`GpuDevice`, `ThreadPool`, `Logger`, `FramePacer`, `GameRunner`) use the 
Non-Virtual Interface (NVI) pattern with explicit dependency injection and `eastl::unique_ptr` 
ownership.


## Quick Example

### 1. Define Components & Entity Archetypes

``` cpp
import ecs;
using namespace gen;

// Aggregate components (split into SoA columns automatically)
struct Position { float x, y, z; };
struct Velocity { float dx, dy, dz; };
struct Health   { unsigned int hp; };
struct Damage   { unsigned int hp; };
struct DebugMarker {}; // 0-byte tag component

// Entity archetype definitions
struct Player { using Components = List<Position, Velocity, Health, DebugMarker>; };
struct Enemy  { using Components = List<Position, Velocity, Health>; };
struct Bullet { using Components = List<Position, Velocity, Damage>; };
```

### 2. Write Stateless Systems

``` cpp
import ecs;
using namespace gen;

struct TimeState { float elapsed = 0.0f; };
struct EntityDiedEvent { ecs::Entity entity; };

struct MovementSystem {
  WITH(Position, Velocity)
  READS(Velocity)
  WRITES(Position)
  DO(ecs::Ref<Position> pos, ecs::Ref<Velocity> vel, ecs::Res<TimeState>, float dt) {
    auto& [x, y, z] = pos;
    auto& [dx, dy, dz] = vel;
    x += dx * dt;
    y += dy * dt;
    z += dz * dt;
  }
};

struct DeathSystem {
  WITH(Health)
  READS(Health)
  WRITES()
  WRITES_EVENT(EntityDiedEvent)
  NO_VEC
  DO(
    ecs::Commands cmd,
    ecs::Entity entity,
    const Health& hp,
    ecs::EventWriter<EntityDiedEvent> died,
    float
  ) {
    if (hp.hp == 0) [[unlikely]] {
      cmd.destroy(entity);
      died.send(EntityDiedEvent{entity});
    }
  }
};

using PhysicsSystems = List<MovementSystem, DeathSystem>;
```

### 3. Build a World & Step the Simulation

``` cpp
import core;
import ecs;

using GameWorld = ecs::WorldFromList<
  ecs::ArchetypeBuilder<Player, Enemy, Bullet>::type
>::type;

int main() {
  auto game = core::Game<GameWorld>::create()
    .with_seed(42u)
    .with_fixed([](GameWorld& w, float fixed_dt) {
      ecs::Pipeline::run_par<PhysicsSystems>(w, fixed_dt);
    }, 120.0f);

  game.world().insert_resource<TimeState>();
  ecs::Entity player = game.world().spawn<Player>(
    Position{0.0f, 0.0f, 0.0f},
    Velocity{2.0f, -1.0f, 0.0f},
    Health{255},
    DebugMarker{}
  );

  // Runs the engine for 500 frames
  game.step(500);
}
```

## Under the Hood

![Prism ECS Compile-Time Aggregate Dispersion](https://raw.githubusercontent.com/uptudev/public_assets/59ecdc83e7842ceb599662a7bf747a377bb4bb36/prism/prism_reflection.svg)

### Compile-Time Aggregate Reflection (`generics`, `archetypes`)
* **Arity Probing (`FieldCount<T>`)**: Uses C++20 SFINAE brace-initialization (`T{AnyField{}...}`) 
to deduce field counts while guarding against nested aggregate brace-elision via 
`!eastl::is_aggregate_v` and C++20 concepts (`ReflectableAggregate`, `Component`).
* **Structured-Binding Dispersion (`AggregateTraits<T, N>`)**: Unpacks up to 32 fields 
via structured bindings into `eastl::tie` reference tuples to generate parallel `eastl::vector` columns.
* **Zero-Byte Tags**: 0-field structs constrain on `TagComponent` (`ComponentStorage<TagComponent T>`) 
and inherit privately inside `ArchetypeStorage` via Empty Base Optimization (EBO).

### Stage Graph & Zero-Copy SIMD Views (`view`, `pipelines`)
* **Compile-Time Conflict Packing**: `Pipeline::BuildStages` inspects component, 
resource (`Res`/`ResMut`), and event (`ReadsEvents`/`WritesEvents`) access sets to 
merge non-conflicting systems into shared worker barriers.
* **Restricted SIMD Lanes**: `View::par_each` scales chunk counts to worker count 
and unpacks `__restrict`-qualified column pointers into `LOOP_IVDEP` loops via 
register-bound `ecs::Ref<T>` views.

### Events, Commands & Eager References (`events`, `commands`, `refs`, `world`)
* **Double-Buffered Event Bus (`EventQueue<T>`)**: Per-worker `EventWriter<T>` 
buffers avoid lock contention and swap into a contiguous `EventReader<T>` span on `world.flush()`.
* **Batch Command Flush & `EntityRef`**: `Commands` emits `SpawnEvent`, `DestroyEvent`, 
and `BindRefEvent` records; `world.flush()` pre-reserves spawns, sorts destroys 
descending per archetype, and invalidates incoming `EntityRef`s via `BackRefTable`.

### Parallel Spatial Broadphase (`collisions`)
* **Morton-Hashed Spatial Grid**: `SpatialGrid` scans bounding radii via SIMD, 
bins proxies into a flat L2-resident counting-sort grid, and runs an 8-octant / 
14-halfspace AVX2/SSE2/NEON query with archetype interaction bitmasks.

## Building

Requires CMake and a C++20 compiler with named-module support at minimum.

### Windows

Both Clang and MSVC (Visual Studio 17 2022) should work fine for Windows builds.

``` powershell
# Configure and build
cmake -B build -S .
cmake --build build

# Run the simulation & collision stress test
.\build\Release\prism.exe
```

### Linux/BSD

Either GCC or Clang will work fine for UNIX-like builds.

``` sh
# Configure and build
cmake -B build -S .
cmake --build build

# Run the simulation & collision stress test
./build/Release/prism
```

## Project Layout

``` text
src/
├── main.cpp                    # Simulation & spatial broadphase stress test
├── core/
│   ├── mod.cppm                # Core module aggregator
│   ├── aliases.cppm            # Primitive type, EASTL Option, & memory-order aliases
│   ├── allocator.cpp           # Global snmalloc overrides for EASTL / C++ runtime
│   ├── assets.cppm             # Typed generational asset pools & async ThreadPool loader
│   ├── clock.cppm / .cpp       # NVI FrameTimer, hybrid sleep/spin FramePacer, & fixed-dt accumulator
│   ├── game.cppm / .cpp        # Game<WorldType> fluent builder & NVI GameRunner sync barriers
│   ├── macros.hpp              # Cross-compiler force-inline, loop vectorization macros, & DSL macros
│   ├── rng.cppm                # SplitMix64 + xoshiro256** per-worker PRNG pool
│   └── thread_pool.cppm/.cpp   # Chase-Lev work-stealing deque & NVI ThreadPool
├── debug/
│   ├── mod.cppm                # Debug module aggregator
│   └── logger.cppm / .cpp      # Allocation-free NVI ANSI stderr logger
├── ecs/
│   ├── mod.cppm                # ECS module aggregator
│   ├── generics.cppm           # Compile-time type lists & 32-field aggregate reflection
│   ├── entities.cppm / .cpp    # Entity IDs & intrusive free-list EntityRegistry
│   ├── archetypes.cppm         # SoA ComponentStorage & Archetype<Cs...>
│   ├── components.cppm         # Component structs & entity archetypes
│   ├── refs.cppm               # EntityRef handles & open-addressed BackRefTable
│   ├── events.cppm             # Lock-free per-worker double-buffered EventQueue
│   ├── commands.cppm           # Event-backed Commands & WorldTable dispatch
│   ├── view.cppm               # Filtered synchronous & parallel archetype query views
│   ├── world.cppm              # World<Archetypes...>, resources, & batch flush routines
│   ├── pipelines.cppm          # Compile-time stage graph & Pipeline unroller
│   ├── collisions.cppm / .cpp  # Parallel Morton spatial hash grid & CollisionPipeline
│   └── systems.cppm            # Physics, player controller, collision rules, & cleanup systems
├── platform/
│   ├── mod.cppm                # Platform module aggregator
│   └── window.cppm / .cpp      # NVI SDL3 window & frame/fixed-step InputState
└── render/
    ├── mod.cppm                # Render module aggregator
    └── gpu.cppm / .cpp         # NVI SDL_GPU device & instanced SoA renderer
```

## Roadmap / TODOs

### ✔ ️ECS & Core Engine
- [x] **Batch `flush_spawn()` / `flush_destroy()`:** Group deferred spawns by target 
archetype to pre-reserve column capacity once per frame, and sort/compact `PendingDestroy` 
rows descending to minimize random cache misses during swap-and-pop.
- [x] **Query filters (`With<...>`, `Without<...>`, ~~`Changed<...>`~~):** Extend `View` 
matching beyond exact component presence to support exclusion filters ~~and change 
detection~~ (components don't change; removed `Changed<...>` from TODO).
- [x] **Dynamic chunk sizing:** Scale `kTargetChunks` in `View::par_each` based 
on `pool.thread_count()` rather than a hardcoded constant (`128`), and guard 
against `jobs` exceeding `kMaxTotalChunks`.
- [x] **System dependency / stage graph:** Allow grouping systems into parallelizable 
stages (read/write component access sets) instead of strictly serializing every 
system barrier in `Pipeline::run_par`.
- [x] **Aggregate reflection > 4 fields:** Extend `AggregateTraits` (or generate 
via macro/pack) to support components with 5+ fields.
- [X] **Eager entity references (`EntityRef` & `BackRefTable`):** Support `EntityRef` 
component fields with compile-time member-pointer binding (`bind_ref<&Comp::field>`) 
and automatic invalidation on target destruction.

### ✔ Engine Subsystems & Data Layer
- [x] **World resources / singletons (`World::resource<T>()`):** Typed global state 
(`InputState`, `TimeState`, `Camera`, `PhysicsConfig`) injectable into systems 
via `ecs::Res<T>` and `ecs::ResMut<T>`.
- [x] **Event / message bus (`EventQueue<T>`):** Double-buffered, lock-free per-worker 
buffers flushed at frame boundaries (`CollisionEvent`, `DamageEvent`, `SpawnSoundEvent`) to
decouple systems.
- [x] **Handle-based asset manager:** Generational handle pool (`AssetHandle<Mesh>`, 
`AssetHandle<Texture>`) with background streaming jobs dispatched onto `ThreadPool`.
- [x] **Deterministic PRNG & fixed-timestep accumulator:** Split `FramePacer` into 
a fixed-dt simulation step (e.g., `120 Hz`) and variable-dt render interpolation 
(`alpha`), paired with per-worker `xoshiro256**` RNG streams.

### Spatial, Audio & Platform
- [x] **Broadphase spatial partitioning:** Flat, cache-friendly spatial hash grid 
or 2D/3D BVH rebuilt in parallel each physics step to avoid O(N²) collision checks.
- [ ] **Transform hierarchy (`Parent` / `Children` + `LocalToWorld`):** Depth-sorted 
or dirty-flagged transform propagation pass for attached hitboxes, weapons, and 
camera rigs.
- [x] **Windowing & input layer:** Integrate SDL3.
- [x] **First-person player controller:** Entity-backed `CameraLook` component with
WASD + mouse look using relative cursor capture.
- [x] **Rendering backend:** Bring up a minimal Vulkan / D3D12 or WebGPU renderer 
driven by a `RenderSystem` querying `Position` + mesh/sprite components.
- [ ] **Audio engine (`miniaudio` / XAudio2):** Lock-free command queue fed by 
an `AudioSystem` querying positional emitters (`Position` + `AudioSource`).

### Tooling & Build
- [x]  **Tracy profiler integration:** Per-system `Pipeline` zones, worker thread naming, `FrameMark` boundaries, and `snmalloc` allocation tracking.
- [ ] **Scene serialization & hot-reload:** Binary or JSON/TOML world snapshot 
loader/saver leveraging `AggregateTraits` reflection to serialize component columns 
directly.
- [X] **CMake default configuration:** Set `Release` as the default build configuration 
for multi-config generators so accidental `Debug` (`/Od`) builds don't tank frame 
times.
- [X] **Cross-platform parity:** Replace MSVC-specific `[[msvc::forceinline]]` 
/ `#pragma loop(ivdep)` pragmas with portable wrappers in `macros.hpp`.

## License

This project is licensed under the **BSD 3-Clause License** — see the [LICENSE](LICENSE) 
file for details.
