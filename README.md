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
  <a href="#roadmap--todos"><img src="https://img.shields.io/badge/status-ECS_mostly_done-purple?style=flat-square" alt="Status" /></a>
  <a href="#roadmap"><img src="https://img.shields.io/github/repo-size/uptudev/prism?style=flat-square&color=f92672" alt="Repository size" /></a>
  <a href="https://github.com/uptudev/prism/tree/main"><img
src="https://img.shields.io/endpoint?url=https://tokei.kojix2.net/badge/github/uptudev/prism/lines&style=flat-square" alt="Lines of code" /></a>
</div>

___

**Prism** is a C++20 archetype-based Entity Component System game framework built 
for data-oriented simulation. It lets you write gameplay data and logic using plain 
C++ structs while automatically storing everything in contiguous, SIMD-friendly 
Structure-of-Arrays (SoA) tables and parallelizing iteration across a work-stealing 
thread pool.

> **Status:** Early engine/ECS foundation — no renderer, windowing, or asset pipeline wired up yet.


## Contents

- [Overview](#overview)
- [Quick Example](#quick-example)
  - [1. Define Components & Entity Archetypes](#1-define-components--entity-archetypes)
  - [2. Write Stateless Systems](#2-write-stateless-systems)
  - [3. Build a World & Step the Simulation](#3-build-a-world--step-the-simulation)
- [Under the Hood](#under-the-hood)
  - [Compile-Time Aggregate Reflection (`generics`, `archetypes`)](#compile-time-aggregate-reflection-generics-archetypes)
  - [Zero-Copy SIMD Views (`view`, `pipelines`)](#zero-copy-simd-views-view-pipelines)
  - [Lock-Free Commands & Eager Back-References (`commands`, `refs`, `world`)](#lock-free-commands--eager-back-references-commands-refs-world)
- [Building](#building)
- [Project Layout](#project-layout)
- [Roadmap / TODOs](#roadmap--todos)
  - [ECS & Core Engine](#ecs--core-engine)
  - [Engine Subsystems & Data Layer](#engine-subsystems--data-layer)
  - [Spatial, Audio & Platform](#spatial-audio--platform)
  - [Tooling & Build](#tooling--build)
- [License](#license)

## Overview

In Prism, entities, components, and systems are defined without macros, base classes, 
or runtime registration; users of the Rust library [Bevy](https://bevy.org/) may 
find some syntax similar, but with a few distinct changes (both for optimization 
and because C++ is not Rust):

* **Components** are plain aggregate structs (up to 4 fields for now) or empty 
tag structs. Prism reflects their fields at compile time and splits them into separate 
per-field vectors for SIMD vectorization purposes. Empty tag components take zero 
bytes of storage.
* **Entities** are lightweight numeric handles (`ecs::Entity`) grouped into compile-time 
archetype tables based on their component signature. They are simply the unique 
integer ID for a given spawned entity.
* **Systems** are stateless structs with an `update(...)` method. Queries automatically 
match every archetype containing the requested components, unpack their fields 
into register references (`ecs::Ref<T>`), and split work across worker threads. 
As long as systems only do simple arithmetic on component data, they are fully 
vectorized into AVX2 instructions. 
* **Deferred Commands & Safe References** allow worker threads to queue `spawn`, 
`destroy`, and `bind_ref` operations lock-free during parallel execution, flushing 
them deterministically at the end of each frame while eagerly clearing `ecs::EntityRef` 
handles when targets die.


## Quick Example

### 1. Define Components & Entity Archetypes

Components are standard C++ aggregates, and entity archetypes declare their component 
signature via `gen::List`:

```cpp
import ecs;
using namespace gen;

// Aggregate components (split into SoA columns automatically)
struct Position { float x, y, z; };
struct Velocity { float dx, dy, dz; };
struct Health   { unsigned int hp; };
struct Damage   { unsigned int hp; };

// Zero-field tag component (occupies 0 bytes in archetype tables)
struct DebugMarker {};

// Entity archetype definitions
struct Player { using Components = List<Position, Velocity, Health, DebugMarker>; };
struct Enemy  { using Components = List<Position, Velocity, Health>; };
struct Bullet { using Components = List<Position, Velocity, Damage>; };
```

### 2. Write Stateless Systems

Systems declare the components they query via `Components` and define a static 
`update` function. Multi-field components unpack via structured bindings (`ecs::Ref<T>`), 
while single-field components bind directly as `T&`. Leading `ecs::Commands` and 
`ecs::Entity` parameters are injected automatically when present in the signature:

```cpp
import ecs;
using namespace gen;

struct MovementSystem {
  using Components = List<Position, Velocity>;

  static void update(ecs::Ref<Position> pos, ecs::Ref<Velocity> vel, float dt) {
    auto& [x, y, z] = pos;
    auto& [dx, dy, dz] = vel;
    x += dx * dt;
    y += dy * dt;
    z += dz * dt;
  }
};

struct BulletCleanupSystem {
  using Components = List<Position, Damage>;

  static void update(ecs::Commands cmd, ecs::Entity entity, ecs::Ref<Position> pos, Damage&, float) {
    auto& [x, y, z] = pos;
    if (x > 1.667f) {
      cmd.destroy(entity);
      cmd.spawn<Bullet>(
        Position{0.0f, y, z},
        Velocity{1.0f, 1.0f, 0.0f},
        Damage{1}
      );
    }
  }
};

using PhysicsSystems = List<MovementSystem, BulletCleanupSystem>;
```

### 3. Build a World & Step the Simulation

Deduplicate entity archetypes into a `World` type, spawn initial entities, and 
attach a `Pipeline` to `core::Game`:

```cpp
import core;
import ecs;

using GameWorld = ecs::WorldFromList<
  ecs::ArchetypeBuilder<Player, Enemy, Bullet>::type
>::type;

int main() {
  auto game = core::Game<GameWorld>::create()
    .with_par(ecs::Pipeline::run_par<PhysicsSystems>);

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
to deduce field counts at compile time while guarding against nested aggregate 
brace-elision via `!std::is_aggregate_v`.
* **Structured-Binding Dispersion (`AggregateTraits<T, N>`)**: Unpacks fields via 
`auto& [a, b, c] = v` into `eastl::tie` reference tuples to generate parallel `eastl::vector` 
columns (`x[0..N]`, `y[0..N]`, `z[0..N]`).
* **Zero-Byte Tags**: 0-field structs specialize to `ComponentStorage<T, true>` 
and inherit privately inside `ArchetypeStorage` via Empty Base Optimization (EBO).

### Zero-Copy SIMD Views (`view`, `pipelines`)
* **Restricted SIMD Lanes**: `View::par_each` partitions matching archetypes into 
16-entity-aligned `ChunkJob`s on the Chase-Lev work-stealing `ThreadPool`. `ComponentStorage::with_ptrs` 
extracts `__restrict`-qualified column pointers into `LOOP_IVDEP` loops for auto-vectorization.
* **On-the-Fly Register Views (`ecs::Ref<T>`)**: `make_ref` binds `eastl::tie(ptrs[i]...)` 
in registers with zero AoS marshalling or heap allocation.

### Lock-Free Commands & Eager Back-References (`commands`, `refs`, `world`)
* **Per-Worker Command Buckets**: Worker threads record deferred `spawn`, `destroy`, 
and `bind_ref` records into 64-byte cache-line-aligned thread-local buckets without 
locks, replaying them deterministically during `world.flush()`.
* **Member-Pointer Reflection (`EntityRef`)**: `cmd.bind_ref<&Homing::target>(owner, target)` 
resolves the field's SoA column index at compile time and registers a type-erased 
clearer in `BackRefTable` so references are automatically zeroed when `target` 
is destroyed.

## Building

Requires a C++20 compiler with named-module support (MSVC / Visual Studio 2022+ 
recommended on Windows) and CMake.

```powershell
# Configure and build in Release mode (required for AVX2 auto-vectorization and inlining)
cmake -B build -G "Visual Studio 17 2022"
cmake --build build --config Release

# Run the 1M-entity ECS stress test
.\build\Release\prism.exe
```

## Project Layout

```text
src/
├── main.cc                  # 1M-entity simulation & flush stress test
├── allocator.cc             # Global snmalloc overrides for EASTL / C++ runtime
├── core/
│   ├── mod.cpp              # Core module aggregator
│   ├── aliases.cpp          # Primitive type & atomic/memory-order aliases
│   ├── clock.cpp / .cc      # FrameTimer & hybrid sleep/spin FramePacer
│   ├── game.cpp / .cc       # Game<WorldType> loop & GameRunner sync barriers
│   ├── macros.hpp           # Cross-compiler force-inline & loop vectorization macros
│   └── thread_pool.cpp/.cc  # Chase-Lev work-stealing deque & ThreadPool
├── debug/
│   ├── mod.cpp              # Debug module aggregator
│   └── logger.cpp / .cc     # Allocation-free ANSI stderr logger
└── ecs/
    ├── mod.cpp              # ECS module aggregator
    ├── generics.cpp         # Compile-time type lists & aggregate field reflection
    ├── entities.cpp / .cc   # Entity IDs & intrusive free-list EntityRegistry
    ├── archetypes.cpp       # SoA ComponentStorage<T> & Archetype<Cs...>
    ├── components.cpp       # Example component structs & entity archetypes
    ├── refs.cpp             # EntityRef handles & open-addressed BackRefTable
    ├── commands.cpp         # Per-worker deferred spawn/destroy/bind_ref buckets
    ├── view.cpp             # Synchronous & parallel archetype query views
    ├── world.cpp            # World<Archetypes...>, registry, & flush routines
    ├── pipelines.cpp        # Static Pipeline::run_par / run_sync unroller
    └── system.cpp           # MovementSystem, BulletCleanupSystem, PhysicsSystems
```

## Roadmap / TODOs

### ✔ ️ECS & Core Engine
- [x] **Batch `flush_spawn()` / `flush_destroy()`:** Group deferred spawns by target 
archetype to pre-reserve column capacity once per frame, and sort/compact `DestroyBucket` 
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

### Engine Subsystems & Data Layer
- [x] **World resources / singletons (`World::resource<T>()`):** Typed global state 
(`InputState`, `TimeState`, `Camera`, `PhysicsConfig`) injectable into systems 
via `ecs::Res<T>` and `ecs::ResMut<T>`.
- [x] **Event / message bus (`EventQueue<T>`):** Double-buffered, lock-free per-worker 
ring buffers flushed at frame boundaries (`CollisionEvent`, `DamageEvent`, `SpawnSoundEvent`) 
to decouple systems.
- [ ] **Handle-based asset manager:** Generational handle pool (`AssetHandle<Mesh>`, 
`AssetHandle<Texture>`) with background streaming jobs dispatched onto `ThreadPool`.
- [ ] **Deterministic PRNG & fixed-timestep accumulator:** Split `FramePacer` into 
a fixed-dt simulation step (e.g., `120 Hz`) and variable-dt render interpolation 
(`alpha`), paired with per-worker `xoshiro256**` RNG streams.

### Spatial, Audio & Platform
- [x] **Broadphase spatial partitioning:** Flat, cache-friendly spatial hash grid 
or 2D/3D BVH rebuilt in parallel each physics step to avoid O(N²) collision checks.
- [ ] **Transform hierarchy (`Parent` / `Children` + `LocalToWorld`):** Depth-sorted 
or dirty-flagged transform propagation pass for attached hitboxes, weapons, and 
camera rigs.
- [ ] **Windowing & input layer:** Integrate SDL3.
- [ ] **Rendering backend:** Bring up a minimal Vulkan / D3D12 or WebGPU renderer 
driven by a `RenderSystem` querying `Position` + mesh/sprite components.
- [ ] **Audio engine (`miniaudio` / XAudio2):** Lock-free command queue fed by 
an `AudioSystem` querying positional emitters (`Position` + `AudioSource`).

### Tooling & Build
- [ ] **Debug telemetry & profiler overlay:** Frame-time histograms, per-system 
`Pipeline` timings, worker thread steal/pop metrics, and Dear ImGui integration.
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
