# Lightning and explosion VFX over COM

`zahlen_vfx` (`extensions/VFX/`) implements lightning, explosions, and combat
impacts over public COM capability interfaces (`IEngine`, `IEntities`,
`IDebugDraw`, `IAudioDevice`, `ISceneResourceCache`, and `ITextureCache`). It
owns no raw `BufferID` or `MaterialID` handles and requires no device-loss
callbacks because renderer handles are virtualized.

Link `zahlen_vfx` (or load `zahlen_plugin_vfx`, plugin name `vfx`) and include
`<VFX/Lightning.hpp>`, `<VFX/Explosion.hpp>`, or `<VFX/CombatFX.hpp>`.

## Lightning (`<VFX/Lightning.hpp>`)

- `ZHLN::VFX::LightningBoltComponent` stores `start`, `target`, `color`,
  `intensity`, `age`, `lifetime`, `seed`, and `branchCount`.
- `SpawnLightningBolt(IEngine&, const LightningBoltComponent&)` validates the
  parameters, spawns the bolt entity, spawns a child point-light entity carrying
  `Components::HierarchyComponent`, `Components::LightComponent`, and
  `Components::LifespanComponent` (`fadeLight = true`), and posts one
  `AudioEventType::OneShot3D` event for `kLightningClip`.
- `StepLightning(IEntities&, IDebugDraw&, FrameDt)` (and the `IEngine&`
  overload) advances `age`, despawns bolts once `age >= lifetime`, and submits
  deterministic midpoint-displaced trunk and forked branch polylines to
  `IDebugDraw::AddRibbon` with no heap allocations.

Call `StepLightning` on the host main thread before `FinishFrame` (for example
in `OnBeforeRender`). `VFXPlugin` invokes it automatically from
`OnBeforeRender`. `IDebugDraw` submissions queued before `FinishFrame` stay
intact for `RenderSystem` and reset automatically at `FinishFrame` exit.

## Explosions (`<VFX/Explosion.hpp>`)

- `AcquireExplosionTextures(ITextureCache&)` uploads the shared procedural
  smoke (`kSmokeTextureName`) and crater (`kCraterTextureName`) textures once
  during initialization. Pair it with `ReleaseExplosionTextures` at shutdown so
  reference counts return to zero. `VFXPlugin` manages this pair automatically
  in `OnStart` and `OnStop`.
- `SpawnExplosion(IEngine&, ISceneResourceCache&, const ExplosionConfig&)`
  returns a non-owning `SpawnedExplosion` containing standard ephemeral ECS
  entities, each carrying `Components::LifespanComponent` for automatic removal
  by `TickLifespans`:
  - A fading point light (`fadeLight = true`).
  - A rising smoke `ParticleEmitterComponent`.
  - A `MeshParticleEmitterComponent` whose primitive box mesh and material are
    acquired from `ISceneResourceCache` and bound to the emitter entity via
    `BindEntity`.
  - Up to `kMaxPhysicalDebris` (16) optional colliding dynamic debris chunks
    spawned with `PrimitiveResources::Spawn(..., SpawnBody::Dynamic, motion)`.
  - An optional crater decal spawned with `PrimitiveResources::SpawnDecal`,
    aligned to `config.normal` via `FromTo`.
  - One `AudioEventType::OneShot3D` event (`kExplosionClip`) when `postAudio`
    is enabled.

When `config.textures` leaves a texture ID empty, `SpawnExplosion` queries
`ITextureCache::Find` without retaining a new reference, avoiding per-spawn
reference-count growth.

## Verification host

Run `zahlen-scene-host --terrain-demo` to exercise lightning, explosions,
combat impacts, and snow terrain heightfields together through `COM::IPlugin` and
`HostUI`. See [COMTerrainCombatHosts.md](COMTerrainCombatHosts.md) for terrain
and combat impact details.
