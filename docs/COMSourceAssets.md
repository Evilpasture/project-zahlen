# Source and StudioModel authoring

Link `zahlen_bsp_assets` and include `<BSP/StudioModelAssets.hpp>` to decode and
upload Source `StudioModel` (`.mdl`) assets.

## Usage

```cpp
auto files  = engine.Services()->Query<IAssetFileProvider>();
auto assets = engine.Services()->Query<IAssetLibrary>();

BSP::SourceVFS source(*files);         // borrowed file provider
source.AddSearchPath("import/source"); // optional disk fallback

BSP::StudioAssetOptions options;       // default import settings, BLAS enabled
auto asset = BSP::LoadStudioAsset(*assets, *engine.Graphics(), source,
                                  "models/props/chair.mdl", options);
if (!asset) return std::unexpected(asset.error());

auto entities = assets->Instantiate(asset->hash, SpawnPhysicsDesc {});
if (entities.empty()) return std::unexpected(Error::AssetNotCached);
```

`LoadStudioAssetFromMemory` accepts caller byte spans, and `UploadStudioAsset`
accepts parsed `StudioModelData`. CPU bounds use `FVec3`.

`SourceVFS` can borrow an `IAssetFileProvider` or `FS::VirtualFileSystem` (or be
default-constructed for disk-only search). Reads check the embedded map pak
first, then the file provider's VFS, and finally case-insensitive disk search.
The supplied provider must outlive `SourceVFS` and all of its copies. Empty
files and missing files are distinguished. Companion `.vvd`, `.vtx`, optional
`.phy`, VMT includes, and texture files resolve through the same search order.

## Ownership and errors

- `UploadStudioAsset` validates CPU stream sizes, indices, and bounds before
  allocating GPU resources. Errors from mesh, texture, and material calls are
  returned directly to the caller.
- If a step fails before registration finishes, uploaded meshes and textures are
  destroyed. Once `RegisterPrefab` succeeds, the engine cache owns the mesh
  buffers. The returned `StudioAsset` holds the newly acquired texture handles
  with no automatic destructor teardown: keep the manifest while entities use
  the model, and unload those textures only after despawning users and clearing
  the prefab cache.
- A cache hit acquires no new resources and returns an empty texture manifest,
  so the original owner must keep its textures alive. Because the virtual path
  is the cache key, use a distinct path when changing import options.
- Source read and parse errors fall back to a box placeholder, while GPU or
  asset capability errors fail directly without substituting a placeholder.
- Set `PrefabPartInfo::useBoxForMeshCollider` to use a box for static mesh and
  dynamic box collision. It requires `hasBoxCollider` and cannot be combined
  with a triangle collision asset.
- BLAS generation is enabled by default. Pass `buildBLAS = false` for
  raster-only uploads.

See [world BSP authoring](COMBSPWorldAssets.md) for map import. Device-loss
recovery requires explicit host re-upload.

## Known issues

- BLAS creation crashes under Mesa lavapipe. Pass `buildBLAS = false` for
  software Vulkan runs.
