# Terrain and combat impact VFX over COM

Terrain tiles and combat impact effects live in `extensions/Terrain/`
(`zahlen_terrain`) and `extensions/VFX/` (`zahlen_vfx`). Both operate strictly
through public COM capability interfaces and attach all GPU and physics
lifetimes directly to ECS entities.

## Terrain (`<Terrain/Terrain.hpp>`, `<Terrain/TerrainGeometry.hpp>`)

- `ZHLN::Terrain::Generate(const GenerateInfo&)` produces procedural heightfield
  `Geometry` (`Type::Default`, `Type::Snow`, or `Type::Desert`) and unindexed
  vertex streams on the CPU. `FromHeights` builds the same `Geometry` from
  caller-supplied heights and optional RGBA vertex colors.
- `SampleHeight(const Geometry&, float localX, float localZ)` bilinearly
  samples heights over `[-worldSize / 2, worldSize / 2]`, clamping outside the
  tile bounds.
- `ContentKey(const Geometry&, bool buildBLAS)` hashes the tile grid, vertex
  streams, and `buildBLAS` flag into a deterministic non-zero `CachedMeshID` so
  identical tiles share one upload in `ISceneResourceCache`.
- `SpawnTerrainTile(IEngine&, ISceneResourceCache&, const TileConfig&)` (and
  the overload taking pre-built `Geometry`) uploads and binds the stream mesh
  and material through `PrimitiveResources::SpawnStreamMesh`, optionally
  attaches a matching `Physics::HeightField` static body when
  `config.createCollider` is true, and attaches `TileComponent`.

Despawning the returned entity or calling `IEngine::ClearScene()` automatically
releases the cached mesh lease, cached material lease, and `HeightField` static
body.

`zahlen_plugin_terrain` (plugin name `terrain`) exposes an `IAppLayer` that
accepts an optional chained `Terrain::TileConfig` in `CreateAppLayerRaw` and
despawns its tile entity in `OnStop`.

## Combat impacts (`<VFX/CombatFX.hpp>`)

- `AcquireImpactTextures(ITextureCache&)` and `ReleaseImpactTextures` manage
  the shared bullet-hole decal texture (`kBulletHoleAlbedoName`) once per host
  layer lifetime.
- `SpawnBulletImpact(IEngine&, ITextureCache&, const RaycastResult&, SurfaceType)`
  ignores missed or non-finite hits. For valid hits it:
  - Looks up `kBulletHoleAlbedoName` non-retainingly via `ITextureCache::Find`.
  - Spawns one auto-despawning decal entity via `PrimitiveResources::SpawnDecal`,
    oriented with `FromTo({0, 0, 1}, normal)`.
  - Emits surface-tuned spark segments via `IDebugDraw::AddLine`.
  - Posts one `AudioEventType::OneShot3D` event using `AudioClipForSurface`.
- `EmitTracer(IDebugDraw&, FVec3 start, FVec3 end, ...)` submits a single
  per-frame tracer segment, skipping non-finite endpoints.

## Demo scene

Build with `zahlen_terrain`, `zahlen_vfx`, and `zahlen_scene_host`, then run:

```bash
zahlen-scene-host --terrain-demo
```

The demo (`utils/scene/TerrainDiagnostic.hpp`) spawns a snow terrain tile,
drops dynamic rigid bodies onto the heightfield, triggers periodic impacts,
tracers, lightning strikes, and explosions, and presents pause and quit buttons
through `HostUI`. Passing both `--terrain-demo` and a scene path fails with
`SceneHostError::TerrainConflictsWithScene`.
