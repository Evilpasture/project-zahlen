# Character and animator hosts

## Character controller

Link `zahlen_character_controller` (`Zahlen::CharacterController`) and include
`<CharacterController/CharacterController.hpp>`. Register `Character::Layer` on
your `App`. It installs focused `PrePhysics` systems with typed component
queries and `ActionReader`; movement policy is computed before the engine's
fixed-step character motor runs. There is no per-frame `IEntities` Step path.

The engine runs every fixed motor substep. Your host interprets input and sets
camera-relative movement, sprint and recovery speed, jump requests, yaw, and
interaction tuning. Grounded and velocity state come from
`CharacterMotorStateComponent`. When facing control is requested, the engine
latches and interpolates facing before world transforms propagate. By default,
the motor leaves facing alone.

To attach a character controller, create a body with
`ISimulation::CreateCharacter`, attach `CharacterBodyComponent` and
`TransformComponent` to the entity, and call `Character::Attach(entities, entity)`.
`Attach` does not replace or retire the physics body, and it preserves an
 existing `CharacterMotorComponent` instead of resetting it: gravity,
 acceleration, deceleration and jump speed are the motor's own
 configuration, tuned directly on that component (the intent layer's
 `MovementComponent` carries only gait speed/sprint tuning, timers and
 facing smoothing). `Character::Detach` removes the host's `Movement`,
 `Input`, `HostCharacter`, and motor/state components, while normal scene
 or entity cleanup retires the physics body.

```cpp
// After creating player and attaching its Physics and Transform components:
Character::Attach(*engine.Entities(), player);

// App composition (create the player in an earlier layer's Start):
app.AddLayer(Character::Layer {}).AddLayer(CameraRig::Layer {});
```

### Input and movement

- `Character::ReadInput` reads each player's routed seat and first assigned
  gamepad, handling WASD/gamepad normalization, right-mouse look, jump and
  sprint, trigger threshold, and wheel/D-pad zoom. To pause input capture (for
  example when UI has focus), disable `ControllerComponent` or pass a frozen
  explicit snapshot.
- `Character::Apply` accepts explicit input intent for replay, AI, and
  deterministic tests. Passing `dt <= 0` or a non-finite value does nothing. A
  jump pulse is held across host frames that have no fixed physics substep, but
  if the character is airborne when a substep runs, the engine consumes the
  request rather than buffering it for landing.
- Free-camera mode suppresses movement and jumping while regular deceleration
  still runs. Movement direction uses the previous resolved main-camera yaw.
- Prop pushing is a separate `PrePhysics` system with read-only controller/body
  queries and a scoped `ISimulation` capability. It ignores self and static
  bodies, applies impulses away from the character with no downward component,
  and scales impulse strength by elapsed frame time.

Use only one movement driver per character. The dynamic-component path rejects
native typed `Movement` components.

`Interaction::Layer` uses the same `Start` / `ScopedSystem` pattern for its
door/button movement systems, and `Net::Layer` registers the replication
interpolation system in the Update graph. The remaining host-driven layers and
their blockers are tracked in `todo/ecs_signature_migration.md`.

## Animator controls

Include `<Animation/Animator.hpp>` and link `zahlen_animation_controls`
(`Zahlen::AnimationControls`). Compose the optional playback evaluator
explicitly through `<Animation/Context.hpp>` and `Animation::CreateEngineRef`
(or `Animation::Install` / `IK::Install`). The helper functions author published
POD control components:

- `Animator::Attach` initializes from the root's existing playback settings.
- `Play` requests a track and restarts at time zero, including repeat calls for
  the same track. Pass `-1` to select no clip (values below `-1` are rejected).
- `Seek` rejects negative or non-finite times. `Speed(0)` pauses playback.
- `SetIK` validates fixed-capacity chains and attaches typed storage.
- `Read` copies playback progress without exposing a runtime handle.
- `Detach` removes control and IK components without destroying the `Animator`
  or cached prefab resources.

Clip and gait selection stay in your host code. The animator components are
`Animation::AnimatorComponent` and `Animation::AnimatorControlComponent` from
`<Animation/Components.hpp>`. See [COMRuntimeControls](COMRuntimeControls.md)
for runtime composition and ownership.

## Known issues

- The Uzi rendered animation workload can fault or time out on the second
  rendered tick under Mesa `llvmpipe`.
