# Standalone logic world and benchmark host

Use `find_package(ZahlenBenchmarkViewer CONFIG REQUIRED)` and link
`Zahlen::Benchmark`, `Zahlen::Viewer`, and `Zahlen::Widgets`. The engine exports
`CreateLogicWorld` and `CreateLogicWorldRef`.

## Standalone logic world

`CreateLogicWorld` and `CreateLogicWorldRef` create a reference-counted,
CPU-only runtime for ECS and Jolt physics without creating a GPU device, window,
audio backend, or input context. When no host task scheduler is active, task
dispatch runs inline. Release all `ILogicWorld` runtimes and any retained
capabilities before retiring your host `ProcessScope` scheduler.

`ILogicWorld` exposes borrowed `IEntities` and `ISimulation` pointers. Use
`Query` or `Ref::As` when you need to retain either capability independently.

- **Configuration:** The factory accepts a reflected `PhysicsConfig` chain (or
  uses defaults) and rejects unsupported chains, malformed chains, and zero
  capacities. `LogicWorldInfo` is a reflected output chain reporting effective
  capacities and the active body count.
- **Stepping:** `Advance(dt)` rejects non-finite or non-positive `dt`, flushes
  deferred hierarchy deletions, and steps physics once. It does not run a game
  loop or synchronize transforms. Calling `ISimulation::Step` directly works as
  usual.
- **Components:** Published typed components are limited to `Transform`,
  `WorldTransform`, `Hierarchy`, `Name`, `PBR`, `Physics`, and `PendingDestroy`.
  Canonical names for all engine components (including GPU and audio types) are
  reserved so dynamic POD registration cannot collide with them. Dynamic queries
  cannot access typed engine storage. Dead entities and layout mismatches are
  rejected.
- **Cleanup:** Replacing or detaching `Physics`, deferred hierarchical despawn,
  and `Clear` release physics bodies before removing storage. `Clear` removes
  entity-owned bodies and components, while unattached simulation bodies stay
  caller-managed until you call `DestroyBody` or destroy the world.
- **Physics features:** Body descriptors, inline mesh geometry, heightfields,
  compounds, characters, queries, and mutations are supported. Asset-ID-only
  collision meshes require an asset library and return `AssetNotCached`, so
  supply an inline mesh with an invalid asset ID instead.
- **Threading:** All operations are synchronous and must run on a single host
  thread.

## Physics benchmark workload

`LogicBenchmark` runs a falling cube lattice over a floor slab with growing
batches, a configurable body ceiling, fixed physics ticks, per-body position
readback, and writes into `Transform` storage. Because it iterates entity IDs in
spawn order through scalar COM calls, reported timings include that call
overhead.

Tick history is stored oldest-first and capped at 256 ticks, tracking min, max,
online average, and a monotonic tick timer. `Reset` drops world ownership and
counters (though a separately retained capability keeps its underlying world
alive until released). Initial capacity sizing preserves caller-supplied limits
or raises them, budgeting an extra slot for the floor when the requested
capacity equals the body count.

The headless `zahlen-benchmark` CLI runs the workload without initializing a
renderer. Configure its size with `ZHLN_BENCH_ENTITIES` (entity count, default
`2000`) and `ZHLN_BENCH_TICKS` (fixed-step updates to measure, default `5000`).

## Benchmark viewer

`Viewer` accepts an `IEngine` reference and draws panels (pause, fixed-step
budget, spawn/reset controls, hardware telemetry, stage histories, and CSV
capture) into the host's active `GUI::Frame`. The host owns the GUI context,
font atlas lifetime, input, `BeginFrame`, `End`, and `SubmitUI`.

- `SetFontAtlas` borrows a host-owned atlas until replaced or destroyed. Passing
  null falls back to conservative text metrics.
- `Tick` is idempotent within a host frame. When benchmark panels are hidden,
  physics does not step, while explicitly requested telemetry continues to
  sample.
- Attaching resets the host frame identity and device hint and creates a fresh
  `LogicBenchmark`.
- The first telemetry `Tick` seeds its clock, so three fresh host ticks produce
  two measured capture intervals.

The `zahlen-benchmark-viewer` executable owns its GUI frame and submission loop
and accepts standard `EngineConfig` CLI flags. When `--headless` is set, you
must also pass `--frames N`:

```sh
zahlen-benchmark-viewer --headless --frames 5 --validation-mode Off
```
