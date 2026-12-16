# Combat FX & Surface Impacts (VFX)

## 1. Post-Mortem of Removed Implementation

The previous implementation (`CombatFX.hpp`) acted as an ad-hoc rendering and
memory sub-manager:

* **Custom decal ring buffer**: Maintained an internal vector of custom `Decal`
  structs alongside ECS entities.
* **COM mutex locking**: Polled `engine.Graphics()->IsTextureValid(m_defaultHoleTex)`
  on every frame, invoking a COM virtual call, an internal mutex lock, and a
  hash map lookup.
* **Manual entity cleanup**: Its destructor iterated through its decal list to
  call `Despawn` and `UnloadTexture`.

## 2. Target Architecture

### Core Rule: Decals and Impacts Are Ordinary Entities

### A. Decal Lifecycle via ECS

* Bullet holes are spawned as entities with:
  * `TransformComponent` (positioned and oriented flush to the surface normal).
  * `DecalComponent` (referencing an albedo and normal `TextureID`).
  * `LifespanComponent` (fading transparency or scaling down over time).
* When the decal expires or when the max decal limit is reached, call
  `commands.Despawn(entity)`.
* **Zero manual texture unloading**: Decal textures are cached in
  `ITextureCache` by name or path, so the decal entity holds only the
  `TextureID`.

### B. Impact Tracers and Sparks

* **Sparks**: Emitted via `IDebugDraw::AddLine` (velocity-stretched spark
  lines) or a shared one-shot `ParticleEmitterComponent`.
* **Tracers**: Rendered as line segments via `IDebugDraw::AddLine(start, end, color)`
  with thickness, or as quad billboards via `IDebugDraw::AddBillboards`.

### C. Impact Sound

* Dispatched via a one-shot event:
  ```cpp
  audioDevice.PostEvent(AudioEvent {
      .type     = AudioEventType::OneShot3D,
      .clip     = surfaceAudioClip,
      .position = hitPosition,
      .volume   = 0.8f,
  });
  ```
* No tracking objects or voice handles required.

### D. Simplified Call Site

```cpp
// Spawning a bullet impact becomes a single-pass helper:
void SpawnBulletImpact(
    IEngine& engine,
    ITextureCache& textures,
    const RaycastResult& hit,
    SurfaceType surface
);
// Spawns: 1 decal entity (auto-despawning) + 1 audio event + spark debug lines.
// Returns: void.
```
