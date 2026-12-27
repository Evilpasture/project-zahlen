# Explosion & Impact FX (VFX)

## Architecture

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
