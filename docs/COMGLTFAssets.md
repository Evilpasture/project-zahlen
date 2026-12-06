# glTF CPU documents and capability authoring

Link `zahlen_gltf_assets` (`Zahlen::GLTF`) and include `<glTF/GLTFAssets.hpp>`.
The package decodes glTF/GLB sources with vendored `cgltf` and uploads through
`COM::IAssetLibrary` and `COM::IGraphicsDevice`. Query `COM::IAssetFileProvider`
and `COM::IAssetLibrary` from `engine->Services()` (populated when the host
registers files and loads `zahlen_plugin_assets`).

```cpp
auto files    = engine->Services()->Query<ZHLN::COM::IAssetFileProvider>();
auto assets   = engine->Services()->Query<ZHLN::COM::IAssetLibrary>();
auto document = ZHLN::GLTF::Read(*files, path, options);
if (!document) return document.error();
auto asset = ZHLN::GLTF::Upload(*assets, *engine->Graphics(), engine->Simulation(),
                                *document, {.buildBLAS = true});
if (!asset) return asset.error();
auto entities = assets->Instantiate(asset->hash);
if (entities.empty()) return {};   // nothing was registered or spawned
```

`engine` above is a host-held `COM::Ref<COM::IEngine>`. Instantiation uses
Core's capability boundary; the document and orchestration remain host data.
`Instantiate` answers with the entities it created, so an empty vector is the
whole failure signal -- the engine records *why* in its error sink
(`Engine.Assets`) rather than making the caller carry a code. This example
omits application-specific texture lifetime handling.

## Plugin importer registration

When `zahlen_plugin_gltf` is loaded as an application plugin
(`App::LoadPlugin("gltf")`), its `Start` hook registers a `COM::IAssetImporter`
for `"gltf"` (matching `.gltf` and `.glb` paths) on `COM::IAssetImporters` via
`IEngine::Services()` and unregisters it in `Stop`. Callers without direct
`GLTF::Document` access load and spawn prefabs through `COM::IAssetImporters`
and `COM::IAssetLibrary` without linking `zahlen_gltf_assets`:

```cpp
auto assets = engine->Services()->Query<ZHLN::COM::IAssetLibrary>();
auto hash   = hostAssets->LoadPrefab(assets.Get(), engine->Graphics(), "models/crate.glb");
if (!hash.HasValue()) return hash.error;
auto spawned = assets->Instantiate(
    hash.value, Physics::Pose {.position = {0.0, 1.0, 0.0}}
);
if (spawned.empty()) return {};
Entity root = spawned.front();
```

`LoadPrefabFromBytes` accepts borrowed memory and an optional
`COM::ImporterFormatDesc` chain node when `virtualPath` has no file extension;
remaining chain nodes such as `COM::AssetImportOptions` or `GLTF::ImportOptions`
are forwarded to the importer. `Scene::Instantiate` resolves uncached
`ShapeKind::Prefab` entries through `IAssetLibrary::LoadPrefab` before spawning
entities. Textures uploaded through the plugin are owned by the plugin instance
and unloaded in `OnStop`.

## Data and source ownership

`Decode(bytes, virtualPath, bytesPath, options, assets)` consumes borrowed
bytes synchronously. The result owns node hierarchy, geometry, material
policy, image RGBA bytes, skeletons, animation tracks, morph deltas and CSG
metadata. It retains no cgltf pointers or input-buffer borrows. Texture
bindings use slot-keyed `MaterialTextureSlot` bindings plus CPU image
indices, not fabricated GPU handles. No member pointer crosses COM.

The source reader tries the asset VFS before disk. Relative external buffers
and images resolve against `bytesPath` (the source `.gltf` filename), not the
virtual prefab cache key. `Read` also retains the historical
`resources/assets/` fallback. Embedded GLB images and base64 image data URIs
are decoded to owned pixels. Missing/undecodable images retain the native
best-effort fallback policy; malformed containers/buffer structure fail.
Unsupported extensions remain advisory, including required extensions.

The established material mappings, sampler/UV transforms, emissive scaling,
texture resizing, lights, node-over-mesh morph weights and first-four-position
morph policy are shared with the native loader. Existing partial playback
limitations remain: linear easing and incomplete cubic support are not
changed into a conformance claim. Cubic weight data retains compact value-only
storage; cubic TRS tracks retain tangent/value/tangent triples.

## Upload and ownership

Upload authors unique source primitives once, with separate node-instance
parts. Geometry, skin streams, materials, textures and morph storage go
through `IGraphicsDevice`; collision geometry and flat prefab metadata go
through `IAssetLibrary`. There is no native shape or registry escape.

After successful registration, the cache owns mesh buffers. `Asset::textures`
is an explicit caller-owned manifest: despawn all users, clear the cache, and
only then unload those textures. A cache hit owns no new texture resources.
Different import presentation options require different virtual paths;
conflicting options on a cache hit are rejected. Clear/reload must also wait
until users no longer hold prefab/animation state.

An unpublished upload destroys its newly acquired meshes/textures if a later
operation fails. Material instances and morph allocations use engine-owned
arenas without individual release APIs; their arena space is not reclaimed by
this rollback. Collision entries remain cache-owned until cache clear.
Registration is not an atomic transaction across those arenas/caches.

## GPU recovery

GPU replacement and glTF host recovery use
`IAssetLibrary::ReplacePrefabGPUResources` and `GLTF::RebuildGPUResources`.
Retain the owning Asset and original Document, poll DeviceGeneration in the
host loop, and rebuild before the next frame. The operation keeps CPU prefab
identity and live animator state; it rebinds morph offsets and skinning scratch
without clearing the cache or subscribing a callback. Palette matrices are
republished by the normal animation step/explicit graphics upload.

See [COMPrefabGPURecovery.md](COMPrefabGPURecovery.md) for generation/revision
validation, texture ownership, controlled resets and failure limitations.
RGBA8 glTF capability textures use independent anonymous uploads.

> [!WARNING]
> Do not mix native recovery entry points with a COM owning lease for the same prefab path; both can mutate its ownership state.
