# Explicit host frame staging

Query `IFramePipeline` from `IEngine` when your host needs to read updated world
transforms and finalize camera poses after physics runs, before rendering
submits.

```cpp
#include <Zahlen/COM/IFramePipeline.hpp>

auto pipeline = engine.cast<ZHLN::IFramePipeline>();
if (!pipeline) {
    // Engine does not support staged frames.
}

engine->ProcessEvents();
// Run gameplay logic, animation authoring, and SubmitUI here.

if (auto advanced = pipeline->AdvanceFrame(dt); !advanced.HasValue()) {
    // Report advanced.error. No pending frame remains on failure.
} else {
    // Read current interpolated WorldTransform components here if needed.
    // CameraRig::Layer schedules its typed camera update before CameraSystem
    // during FinishFrame's render graph.
    const auto finished = pipeline->FinishFrame();
    // Report finished.error if needed.
}
```

All calls are synchronous and must run on the single host thread that owns the
frame loop.

> [!WARNING]
> Do not pump events, run another simulation step, or concurrently mutate the world between `AdvanceFrame` and `FinishFrame`, because doing so corrupts the pending frame state.

## Execution order and state

`AdvanceFrame(dt)` freezes the active frame plan, advances haptics and the
fixed-step clock once, and runs the simulation prefix:

1. Input evaluation and reload work.
2. Fixed physics and the simulation, interpolation, and transform propagation
   graph.
3. Main command playback and pending scene cleanup.

`FinishFrame()` runs the remaining frozen plan: camera projection, visibility,
rendering, presentation, and transform history (plus any installed compatibility
camera steps). Entries registered while a frame is pending do not execute until
the next frame.

Do not attach two camera writers (such as a native camera writer and a host
camera writer) to the same entity, because the later writer will overwrite the
earlier pose.

### Error codes and frame counting

The delta time and fixed-step batch cannot change between `AdvanceFrame` and
`FinishFrame`. Calling `Tick(dt)` executes both halves through the same path.

`AdvanceFrame` and `FinishFrame` return `FramePipelineError`:

- `FramePipelineError::FrameInProgress` — `AdvanceFrame` or `Tick` was called
  while a frame is already pending. No clock time is consumed.
- `FramePipelineError::NoPendingFrame` — `FinishFrame` or `CancelFrame` was
  called without an active pending frame.
- `FramePipelineError::InvalidDeltaTime` — `dt` is negative, infinite, or NaN
  (`0` is valid).
- `FramePipelineError::SubsystemFailure` — a stage failed for a reason outside
  this enum. Check the `FramePipeline` log channel for the underlying engine
  error.

`CurrentFrame` counts consumed frames. It increments once when a frame finishes,
once when a pending frame is cancelled, and once when a frame step fails.
Invalid calls (such as `FrameInProgress` or `InvalidDeltaTime`) do not advance
`CurrentFrame`.

### Cancellation, reset, and transform writes

- `CancelFrame()` discards the pending render suffix and counts the consumed
  frame without rolling back simulation or committing camera and transform
  history. Cancelled intermediate poses are not presented.
- Destroying the engine while a frame is pending is safe: teardown releases the
  world without submitting the render suffix.
- Calling `ClearScene()` between halves cancels the pending render before
  replacing the scene, so a subsequent `FinishFrame()` returns `NoPendingFrame`.
- Calling `RecreateGraphicsDevice()` while a frame is pending is rejected. Call
  `FinishFrame()` or `CancelFrame()` first. Device-loss recovery during normal
  presentation works as usual.
- `WorldTransform` is committed before control returns from `AdvanceFrame`.
  Writing a local `Transform` or spawning/despawning entities inside
  `BeforeRender` does not re-run simulation, cleanup, or hierarchy propagation.
  Perform scene mutations in `Tick` before `AdvanceFrame`, and reserve
  `BeforeRender` for reading transforms and updating cameras. Calling camera
  `Apply` before `AdvanceFrame` reads the previous committed world snapshot.

## Application layers

A layer can implement `BeforeRender(IEngine&, float dt)` returning `void` or
`std::expected<void, COM::Error>`. `Application` invokes `BeforeRender` in
registration order after a successful `AdvanceFrame` and before `FinishFrame`.
If a layer returns an error or calls `RequestClose` during `BeforeRender`, `App`
cancels the pending presentation before running `Stop` hooks in reverse order
and preserves the original error.

`CameraRig::Layer` keeps a `BeforeRender` hook only to re-seed a changed main
camera; the camera update itself is a typed Render-graph system registered with
`AddSystem` in `Start`. `FreeCam` has no layer at all: hosts call `Seed` /
`Attach` and register `FreeCam::UpdateSystem` with the scheduler. There is no
per-frame `Step` or `Apply` path over `IEntities` for either host. Systems
registered with `AddSystem<&Fn>` run in the corresponding graph instead of in a
layer callback; see `ARCHITECTURE.md` 3.1.2 and
`todo/ecs_signature_migration.md`.

## Copied graphics diagnostics

`GetDeviceInfo` returns `GraphicsDeviceInfo`, and `Settings` returns
`GraphicsSettings` (or any reflected `GraphicsSettingsSlice`). Renderer and GPU
names are copied into fixed-capacity `String64` and `String256` fields so they
stay valid across renderer recreation.

Before render graph resources have an extent, `GetViewport` uses the
framebuffer extent and clamps the requested subregion.

## Scene host CLI and fallback scene

`zahlen_scene_host` loads scene documents, displays a host-owned `HostUI`, and
provides a per-instance `DefaultPreset` fallback scene (orbiting light, emblem
animation, and popup). Its optional `FileSystemWatcher` and `PresenceClient`
stop in the layer's `Stop` hook while the process scope is still alive.

All mutable preset state (popup and animation settings, plus entity handles) is
per-instance, and a retained COM reference stops stale handles from binding to a
different engine allocation. `ClearFallback` releases that reference and resets
UI state without despawning scene geometry. When switching documents, clear or
replace the scene explicitly.

CLI options include `--scene <path>`, `--frames <N>` (`0` for unlimited), and
`--raster-only` (uploads scenes without building BLAS acceleration structures).
Graphics settings come from the scene document. BLAS generation is enabled by
default, while the fallback scene disables ray-traced reflections in
`--raster-only` mode. Prepare any referenced prefab sources before loading a
scene document.
