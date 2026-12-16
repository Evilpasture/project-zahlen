# Explosion & Impact FX (VFX)

## 1. Post-Mortem of Removed Implementation

The previous implementation (`Explosion.cpp` / `Explosion.hpp`) micromanaged
asset and GPU lifetimes outside the engine caches:

* **Manual bindless texture accounting**: Generated and uploaded 6 procedural
  textures (fire, soil, rings, craters) into unmanaged bindless slots.
* **COM polling for device loss**: Polled `graphics.IsTextureValid` for all 6
  textures and `graphics.IsBufferValid` for debris meshes every frame across
  COM.
* **Hybrid allocation tracking**: Kept an ad-hoc `debrisCached` boolean to
  choose between `ISceneResourceCache` and manual `MeshUpload::Destroy`.
* **Monolithic spawner**: Bundled craters, particles, light flashes, audio, and
  debris physics into one stateful manager with custom cleanup tokens.

## 2. Target Architecture

### Core Rule: The ECS and Existing Caches Own Lifecycles

### A. Component Decomposition

Break explosions into standard, reusable ECS primitives:

1. **Light flash**:
   Entity with `LightComponent` + `LifespanComponent` (fades intensity over
   0.15s).
2. **Shockwave and smoke**:
   Entity with `ParticleEmitterComponent` (using particle emitter textures
   loaded from `base.pak` or provided by `ITextureCache`).
3. **Debris particles**:
   Entity with `MeshParticleEmitterComponent` using primitive box/rock recipes
   managed by `ISceneResourceCache`.
4. **Physical debris chunks (optional)**:
   Spawned via `PrimitiveResources::Spawn(engine, *cache, recipe, pose, material, SpawnBody::Dynamic, motion)`:
   * Automatic `BindEntity` integration.
   * `Despawn(debrisEntity)` releases the mesh lease with no manual destructor
     code.
5. **Ground crater**:
   Entity with `DecalComponent` + `LifespanComponent`.

### B. Shared Textures

* Procedural noise and shockwave textures belong in baked assets loaded through
  `ITextureCache` or created once as static system textures on layer
  initialization.
* Never allocate textures per explosion or poll their validity per frame.

### C. Generic Lifespan System

Add a reusable ECS system for fading and despawning:

```cpp
struct LifespanComponent {
    float remaining = 1.0f;
    float total     = 1.0f;
    bool  fadeLight = false;
};

void TickLifespans(Query<Entity, LifespanComponent&, LightComponent*> query, Commands commands, FrameDt dt) {
    query.Each([&](Entity e, LifespanComponent& life, LightComponent* light) {
        life.remaining -= dt.value;
        if (life.remaining <= 0.0f) {
            commands.Despawn(e);
        } else if (light && life.fadeLight) {
            light->intensity *= (life.remaining / life.total);
        }
    });
}
```
