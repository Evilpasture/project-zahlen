# Optional animation runtime and character motor

Animation is packaged separately from `zahlen_engine`. Plain `CreateEngineRef`
creates an engine without animation modules, animation state, or `Animator` and
`IK` components.

## Composing the animation runtime

- **COM hosts:** Link `Zahlen::AnimationControls`, include
  `<Animation/Context.hpp>`, and construct the engine with
  `Animation::CreateEngineRef(configChain)`. It installs the optional animation
  runtime before returning a regular `IEngine` reference.
- **Native composition roots:** Link `zahlen_animation_controls` and call
  `Animation::Install(engine)` and, if needed, `IK::Install(engine)`. Both calls
  are idempotent, and `IK::Install` installs its animation prerequisite.

Use `<Animation/Animator.hpp>` for capability-based helpers (`Attach`, `Read`,
`Play`, `Seek`, `Speed`, `SetIK`, and `Detach`). Runtime component types live in
`<Animation/Components.hpp>` (`Animation::AnimatorComponent` and
`Animation::AnimatorControlComponent`). IK controls and `AnimationID` are also
declared in the animation extension headers.

Renderer skin and palette upload and imported model data belong to the graphics
and asset subsystems. They do not instantiate or step an animation evaluator on
their own.

## Handle ownership

The animation extension reclaims managed runtime handles when entities are
marked `PendingDestroy`, when the scene is cleared, or when animation components
are removed or replaced. Clients allocating handles directly on a raw `Context`
remain responsible for releasing them.

`Animator::Detach` removes control and IK components without destroying the
prefab or `Animator` state. Cancelled frames and `ClearScene` discard
unpublished graphics palette uploads.

## Character motor

The fixed-step character motor is built into the physics layer. Your host writes
POD desired velocity, acceleration, deceleration, gravity, jump, and facing
values, while input routing, camera-relative movement, and gait selection belong
to host code. See [COMCharacterHost](COMCharacterHost.md).

## Known issues

- The Uzi rendered workload can fault or time out on the second rendered tick
  under Mesa `llvmpipe`.
- `ProceduralAnimation`, `Locomotion`, and `Rig` samples use native extension
  APIs.
