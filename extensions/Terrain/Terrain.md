# Procedural Terrain System

## 1. Post-Mortem of Removed Implementation

The previous implementation (`Terrain.cpp` / `Terrain.hpp`) bypassed the shared
resource cache and spoke raw `IGraphicsDevice` directly:

* **Manual GPU buffer and material bookkeeping**: Every tile called
  `MeshUpload::Upload` and `RegisterMaterial(HashMaterialID(...))` directly and
  kept its own `ResourceScope` (holding an extra `COM::Ref<IGraphicsDevice>` per
  tile).
* **Custom device-loss recovery loop**: Hooked `AddDeviceLostCallback` and
  tracked `DeviceGeneration()` per tile to discard and re-upload vertex buffers
  and materials on reset.
* **Custom entity teardown listener**: Hooked `IEntityLifecycle` to erase tiles
  and release GPU resources outside the cache's own entity cleanup.
* **Separate CPU geometry retention**: Kept full vertex, tangent-frame, surface,
  and height arrays inside `Terrain::System::Impl` solely to survive GPU resets.

## 2. Target Architecture

### Core Rule: Terrain Tiles Are Ordinary Cached Stream Meshes + Heightfield Bodies

A terrain tile must never own raw `BufferID`s, `MaterialID`s, or a device-loss
callback.

### A. Mesh and Material Ownership via `ISceneResourceCache`

1. Generate the tile heightfield and mesh streams on the CPU
   (`Generate(TerrainTileConfig)`).
2. Submit the streams to `ISceneResourceCache::AcquireStreams(contentKey, streams)`
   and acquire the tile material via `ISceneResourceCache::AcquireMaterial(...)`
   (or call `PrimitiveResources::SpawnStreamMesh(...)`).
3. Bind both leases to the tile entity via `ISceneResourceCache::BindEntity(...)`
   and attach `MeshComponent`, `PBRComponent`, and `StaticBodyComponent`
   (created from `Physics::HeightField`).
4. GPU handles (`BufferID` and `MaterialID`) are virtualized across device
   recreation by the renderer, and `Despawn()` / `ClearScene()` teardown is
   handled automatically by `ISceneResourceCache` and `ISimulation` with zero
   custom hooks in `Terrain`.

### B. State Representation (Pure ECS)

Height queries and tile tuning live on a plain component (referencing an
immutable heightmap asset or compact grid):

```cpp
namespace ZHLN::Terrain {

struct TileComponent {
    float worldSize = 70.0f;
    float maxHeight = 12.0f;
    float roughness = 0.85f;
    float metallic  = 0.0f;
};

} // namespace ZHLN::Terrain
```

### C. Composition Helper

```cpp
// Spawns one terrain tile entity (Transform + Mesh + PBR + HeightField static
// body + ISceneResourceCache stream lease). Despawn(entity) tears down both
// GPU and physics resources automatically.
[[nodiscard]] auto SpawnTerrainTile(
    IEngine& engine,
    ISceneResourceCache& cache,
    const TileConfig& config
) -> COM::Result<Entity>;
```
