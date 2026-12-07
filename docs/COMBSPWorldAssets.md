# World BSP authoring

Link `zahlen_bsp_assets` and include `<BSP/BSPAssets.hpp>` to parse and upload
Source BSP worlds and moving-brush submodels.

## Host-owned import documents

`BSPAssets.hpp` provides four functions:

- `ReadAssets` — read a Source VFS or disk file, parse it, and prepare prefabs.
- `DecodeAssets` — parse caller-supplied bytes, retain embedded pak data, and
  prepare prefabs.
- `PrepareAssets` — prepare an already-parsed `Map`.
- `UploadAsset` — upload and register one prepared prefab through
  `IAssetLibrary` and `IGraphicsDevice`, returning a caller-owned `SourceAsset`
  texture manifest.

`PreparedAssets` holds a `SourceVFS`, world and moving-brush geometry documents
(with `FVec3` bounds), and deduplicated `StudioModel` import requests.

```cpp
auto files  = engine.Services()->Query<IAssetFileProvider>();
auto assets = engine.Services()->Query<IAssetLibrary>();
BSP::AssetOptions options;
BSP::SourceVFS source(*files);

auto prepared = BSP::ReadAssets(std::move(source), "maps/level.bsp", options.import);
if (!prepared) return std::unexpected(prepared.error());

for (const auto& document : prepared->prefabs) {
    auto uploaded = BSP::UploadAsset(*assets, *engine.Graphics(), engine.Simulation(),
                                     prepared->source, document, options);
    if (!uploaded) return std::unexpected(uploaded.error());
    session.importedAssets.push_back(std::move(*uploaded)); // persistent ownership ledger
}

for (const auto& model : prepared->studioModels) {
    auto uploaded = BSP::LoadStudioAsset(
        *assets, *engine.Graphics(), prepared->source, model,
        BSP::StudioAssetOptions {.import = options.import, .buildBLAS = options.buildBLAS});
    if (!uploaded) return std::unexpected(uploaded.error());
    session.importedAssets.push_back(std::move(*uploaded));
}
```

Keeping `session.importedAssets` lets you retain ownership of already-uploaded
textures if a later submodel upload fails. `UploadAsset` registers one prefab at
a time. Before unloading texture manifests, despawn all entities using those
prefabs and clear the prefab cache. A cache hit returns no newly owned texture
handles. Because the virtual path is the cache key, pass a different virtual
path when using incompatible import options.

## Imported features

The importer decodes displacement geometry, skybox placement, UVs, VRAD
lightmaps, collision-only tool streams, material resolution (VMT includes,
shader, emission, mask rules, and normal conversion), and lighting diagnostics.

- Moving door and button submodels are split out of the world mesh and collider,
  cached under `<map>#model_N`, and rebased only when their vertices were
  authored in world space (already-local geometry stays local).
- Static VRAD atlas pages (linear `RGBA16F`, uploaded once per document) apply
  to world geometry with dedicated baked-irradiance material bindings and
  Source-unit scaling, without applying to unlit or blended materials.
- Authored lights stay in the scene description rather than being folded into
  the world prefab, and static or dynamic Studio prop requests are uploaded
  explicitly by the host.
- World meshes include meshlets and default-enabled BLAS (pass
  `buildBLAS = false` for raster-only uploads). Skybox geometry uses
  `Background` draw flags and has no physics.
- Colliders support triangle meshes, centered box alternatives, and box
  fallbacks for degenerate triangle streams. Invisible solid tool faces attach
  as an extra child of the first solid part's mesh collider via
  `PrefabPartInfo::additionalMeshCollision` without altering its separate box
  collider. A missing base shape or uncached extra collision is rejected before
  registration.

## Error handling and rollback

Each upload validates vertex and index streams before allocating GPU memory. If
a subsequent upload, material creation, or registration step fails, unpublished
meshes and textures are retired and the call returns an error. Collision cache
entries stay owned by the engine until `ClearCache` and are not rolled back on a
later registration failure.

## Known issues

- Embedded pak files support stored ZIP entries only (compressed entries are not
  supported).
- BLAS creation crashes under Mesa lavapipe. Pass `buildBLAS = false` for
  software Vulkan runs.
- Device-loss recovery requires explicit host re-upload.
