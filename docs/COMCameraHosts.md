# Camera controllers and follow components

`zahlen_freecam` and `zahlen_camera` provide host-side fly and orbit camera
controllers built on `IEntities`, `IActionContext`, and POD camera and transform
components. The engine handles camera matrix projection.

## Composing fly and orbit layers

```cpp
#include <Zahlen/App.hpp>
#include <FreeCam/FreeCam.hpp>
#include <Camera/TargetCamera.hpp>

auto app = ZHLN::App();
app.AddLayer(ZHLN::FreeCam::Layer {});
// Or use the orbit layer and set TargetComponent::target on your camera entity:
// app.AddLayer(ZHLN::CameraRig::Layer {});
```

Each layer calls `Step(IEngine&, dt)` inside `BeforeRender` (between
`IFramePipeline::AdvanceFrame` and `FinishFrame`). `Step` seeds only the main
camera, including after `ClearScene` replaces it.

- `Attach` and `Detach` operate through `IEntities`. Calling `Detach` records an
  opt-out component so subsequent `Step` calls do not re-attach the controller.
  Calling `Attach` clears that opt-out and keeps existing sensitivity, sprint,
  and enabled values while updating speed and mouse-capture settings.
- For custom scheduling, call `ReadInput(IActionContext&)`, keep the copied
  `InputSnapshot`, and call `Apply(IEntities&, snapshot, dt)`. `Apply` does not
  seed cameras. Input is sampled from the primary seat without UI capture
  filtering, so clear or replace snapshot fields when your UI holds focus.
- `FreeCam::Drive(Camera&, settings, snapshot, dt)` exposes standalone fly math
  with normalized movement, sprint, right-mouse or captured-mouse look, and
  pitch clamping. A zero delta seeds the camera without changing its pose, while
  movement and rotation require a positive finite delta.
- Orbit `Apply` visits each rig entity and writes the camera on that same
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

`App`'s `BeforeRender` phase runs after physics, interpolation, transform
propagation, and cleanup, and before camera projection and rendering. Running
camera controllers there reads each target's current world pose for the frame
being rendered. Custom hosts should use `IFramePipeline` directly (see
[COMFramePipeline.md](COMFramePipeline.md) for cancellation and error rules).

Calling `Apply` directly before `AdvanceFrame` reads the previous frame's
committed `WorldTransform`. Always apply local target edits before
`AdvanceFrame`, because hierarchy propagation does not re-run between
`AdvanceFrame` and `FinishFrame`.
