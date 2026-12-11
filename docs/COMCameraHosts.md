# Camera controllers and follow components

`zahlen_freecam` and `zahlen_camera` provide host-side fly and orbit camera
controllers built on typed ECS queries, `ActionReader`, and POD camera and
transform components. The engine handles camera matrix projection.

## Composing fly and orbit systems

Both controllers are signature-driven systems registered with the COM scheduler
in the layer's `Start` (or with `App::AddSystem` for a host with no layer):

```cpp
#include <Zahlen/App.hpp>
#include <FreeCam/FreeCam.hpp>
#include <Camera/TargetCamera.hpp>

auto app = ZHLN::App();
app.AddSystem<&ZHLN::FreeCam::UpdateSystem>(
    ZHLN::System::Stage::Render, ZHLN::System::Placement::Before, "CameraSystem");
// Or install the orbit layer and set TargetComponent::target on your camera:
app.AddLayer(ZHLN::CameraRig::Layer {});
```

`FreeCam::UpdateSystem` takes `Query<const TagComponent&, const Component&,
CameraComponent&>`, `ActionReader` and `FrameDt`; `CameraRig::UpdateSystem`
takes three typed target queries, `ActionReader` and `FrameDt`. The scheduler
derives component accesses from those signatures and places both before the
core `CameraSystem`. Neither controller takes `IEngine&` or walks `IEntities`
per frame.

- `FreeCam::Seed`, `Attach`, and `Detach` operate through `IEntities` at
  composition or scene-load time only. `Seed` attaches the boot camera's tag,
  including after `ClearScene` replaces it. `Detach` records an opt-out
  component so subsequent `Seed` calls do not re-attach the controller;
  `Attach` clears that opt-out and keeps existing sensitivity, sprint, and
  enabled values while updating speed and mouse-capture settings.
- `CameraRig::Layer::BeforeRender` only re-seeds a changed main camera; the
  orbit update itself is a Render-graph system. Hosts without the layer can call
  `CameraRig::Seed` directly.
- `FreeCam::ReadInput(IActionReader&)`, the `InputSnapshot` value, and
  `FreeCam::Drive(...)` remain pure helpers for replay and deterministic tests.
  Input is sampled from the primary seat without UI capture filtering, so clear
  or replace snapshot fields when your UI holds focus.
- `FreeCam::Drive(Camera&, settings, snapshot, dt)` exposes standalone fly math
  with normalized movement, sprint, right-mouse or captured-mouse look, and
  pitch clamping. A zero delta leaves the pose unchanged, while movement and
  rotation require a positive finite delta.
- The orbit system visits each rig entity and writes the camera on that same
  entity. If a fly tag is also attached, the fly controller wins ownership.
  Missing, dead, or `PendingDestroy` targets or cameras are skipped. Orbit reads
  `WorldTransform` when present and falls back to local `Transform`. It supports
  zoom limits, linear distance and FOV convergence, exponential target
  smoothing, and teleport snapping. A zero delta initializes or snaps authored
  orbit state without consuming mouse-look input, and negative or non-finite
  deltas are ignored.

## Declarative follow without extra libraries

For fixed or smoothed target tracking without input polling or extra links,
attach `Components::CameraFollowComponent`
(`Zahlen/Render/RenderComponents.hpp`) and use `Camera::LookAt(FVec3)`
(`Zahlen/Math/Camera.hpp`):

```cpp
entities.Attach(cameraEntity, ZHLN::Components::CameraFollowComponent {
    .target           = player,
    .offset           = {0.0f, 3.0f, 8.0f},
    .lookAtOffset     = {0.0f, 1.0f, 0.0f},
    .smoothing        = 8.0f,
    .snapDistance     = 25.0f,
    .localSpaceOffset = false,
    .lookAtTarget     = true,
});
```

Each frame after transform propagation and before projection, the camera system
resolves `target`'s world position (falling back to `TransformComponent`),
rotates `offset` and `lookAtOffset` when `localSpaceOffset` is true, snaps on
the first update or when target distance exceeds `snapDistance` (`> 0`), applies
exponential smoothing (`1 - exp(-smoothing * dt)`) when `smoothing > 0`, and
calls `Camera::LookAt` toward the offset point when `lookAtTarget` is true.
Null, dead, or `PendingDestroy` targets leave the camera pose alone. Use
`zahlen_camera` or `zahlen_freecam` when you need mouse-driven orbit, zoom
limits, or fly controls.

## Same-frame target timing

The Render graph runs after physics, interpolation, transform propagation, and
cleanup, and before camera projection and present. Signature-driven camera
systems therefore read each target's current world pose for the frame being
rendered. Custom hosts should use `IFramePipeline` directly (see
[COMFramePipeline.md](COMFramePipeline.md) for cancellation and error rules).

Do not attach two camera writers (for example a host fly writer and an orbit
rig) to the same entity, because the later writer overwrites the earlier pose.
Writing a local `Transform` or spawning entities inside `BeforeRender` does not
re-run simulation, cleanup, or hierarchy propagation; perform scene mutations in
`Tick` before `AdvanceFrame`.
