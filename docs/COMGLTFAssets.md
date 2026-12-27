# glTF CPU documents and capability authoring

Link `zahlen_gltf_assets` (`Zahlen::GLTF`) and include `<glTF/Assets.hpp>`.
The package decodes glTF and GLB sources with vendored `cgltf` and uploads
resources through `IAssetLibrary` and `IGraphicsDevice`. Query
`IAssetFileProvider` and `IAssetLibrary` from `engine->Services()` (populated
when the host registers files and loads `zahlen_plugin_assets`).

```cpp
// engine is a host-held COM::Ref<IEngine>.
auto files    = engine->Services()->Query<ZHLN::IAssetFileProvider>();
auto assets   = engine->Services()->Query<ZHLN::IAssetLibrary>();
auto document = ZHLN::GLTF::Read(*files, path, options);
if (!document) return document.error();

auto asset = ZHLN::GLTF::Upload(*assets, *engine->Graphics(), engine->Simulation(),
                                *document, {.buildBLAS = true});
if (!asset) return asset.error();

auto entities = assets->Instantiate(asset->hash);
if (entities.empty()) return {}; // nothing was registered or spawned
```

`Instantiate` returns the entities it created. An empty vector signals failure,
with the underlying error recorded on the `Engine.Assets` error sink. The
snippet above omits application-level texture lifetime cleanup.

## Plugin importer registration

When you load `zahlen_plugin_gltf` (`App::LoadPlugin("gltf")`), its `Start` hook
registers an `IAssetImporter` for `"gltf"` (matching `.gltf` and `.glb` paths)
on `IAssetImporters` via `IEngine::Services()` and unregisters it in `Stop`.
This lets callers load and spawn prefabs through `IAssetImporters` and
`IAssetLibrary` without linking `zahlen_gltf_assets`:

```cpp
auto assets = engine->Services()->Query<ZHLN::IAssetLibrary>();
auto hash   = hostAssets->LoadPrefab(assets.Get(), engine->Graphics(), "models/crate.glb");
if (!hash.HasValue()) return hash.error;

auto spawned = assets->Instantiate(
    hash.value, Physics::Pose {.position = {0.0, 1.0, 0.0}});
if (spawned.empty()) return {};
Entity root = spawned.front();
```

`IAssetImporter::LoadFromBytes` accepts borrowed memory and an optional
`ImporterFormatDesc` chain node when `virtualPath` has no file extension. Other
chain nodes (such as `AssetImportOptions` or `GLTF::ImportOptions`) are
forwarded to the importer. `Scene::Instantiate` resolves uncached
`ShapeKind::Prefab` entries through `IAssetLibrary::LoadPrefab` before spawning
entities. Textures uploaded through the plugin are owned by the plugin instance
and unloaded during `Stop`.

## Data and source ownership

`Decode(bytes, virtualPath, bytesPath, options, assets)` consumes borrowed bytes
synchronously. The returned `Document` owns its node hierarchy, geometry,
material parameters, RGBA image bytes, skeletons, animation tracks, morph
deltas, and CSG metadata, with no borrowed `cgltf` or input-buffer pointers.
Texture bindings use slot-keyed `MaterialTextureSlot` entries and CPU image
indices.

- The reader checks the asset VFS first, then disk, falling back to
  `resources/assets/`.
- Relative external buffers and images resolve against `bytesPath` (the source
  `.gltf` path) rather than the virtual prefab cache key.
- Embedded GLB images and base64 image data URIs decode to owned pixel buffers.
  Missing or undecodable images fall back to defaults, while malformed
  containers or buffer layouts fail.
- Unsupported extensions (including required extensions) are treated as
  advisory.
- Morph targets use node-over-mesh weights and keep the first four position
  morph targets. Animation playback supports linear interpolation, while cubic
  spline support is incomplete (cubic weight tracks store value-only data, and
  cubic TRS tracks store tangent/value/tangent triples).

## Upload and ownership

`Upload` authors each unique source primitive once with separate node-instance
parts. Geometry, skin streams, materials, textures, and morph storage upload
through `IGraphicsDevice`, while collision geometry and prefab metadata register
through `IAssetLibrary`.

- After registration, the asset cache owns mesh buffers and collision entries.
- `Asset::textures` is an explicit caller-owned manifest. At cleanup, despawn
  all entity users, clear the cache, and then unload those textures. A cache hit
  does not own new texture resources.
- Different import presentation options require distinct virtual paths, because
  conflicting options on a cache hit are rejected. Wait until no entity holds
  prefab or animation state before clearing or reloading.
- If an unpublished upload fails partway through, newly created meshes and
  textures are destroyed. Material instances and morph allocations live in
  engine-owned arenas without per-item release, so those arena slots are not
  reclaimed until renderer teardown. Collision entries stay cache-owned until
  the cache is cleared.

## GPU replacement and device resets

GPU handles (`BufferID`, `TextureID`, and `MaterialID`) are virtualized by the
renderer across `IGraphicsDevice::RecreateGraphicsDevice()`, so uploaded prefabs
stay valid after a reset without polling `DeviceGeneration()` or calling a
rebuild helper.

For an explicit between-frame GPU refresh, call
`IAssetLibrary::ReplacePrefabGPUResources` or `GLTF::RebuildGPUResources` with
the owning `Asset` and original retained `Document`. Replacement preserves CPU
prefab identity and live animator state, rebinding morph offsets and skinning
scratch buffers without clearing the cache. Joint palette matrices are
republished by the next animation step or an explicit
`IGraphicsDevice::UpdateJointMatrices` call.

RGBA8 textures uploaded through this package use independent anonymous uploads.
See [COMPrefabGPURecovery.md](COMPrefabGPURecovery.md) for revision validation,
texture ownership, controlled resets, and known issues.

> [!WARNING]
> Do not mix native recovery entry points with a COM resource owner for the same prefab path, because both can mutate resource ownership.
