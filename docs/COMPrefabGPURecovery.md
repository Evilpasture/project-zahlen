# Host-driven prefab GPU replacement

GPU handles (`BufferID`, `TextureID`, and `MaterialID`) are virtualized across
graphics device recreation by the renderer. Existing entities, cached meshes,
textures, and materials remain valid after
`IGraphicsDevice::RecreateGraphicsDevice()` without polling `DeviceGeneration()`
or retaining a CPU `Document`.

When a host wants an explicit between-frame GPU refresh, call
`IAssetLibrary::ReplacePrefabGPUResources` with a fixed-layout
`PrefabGPUReplacementInfo` chain node. It replaces only GPU resources in place
without registering a new prefab or reloading CPU asset data, returning a new
revision number.

## Contract and validation

Call `ReplacePrefabGPUResources` only between frames on the host engine thread.

- The cached `ModelPrefab`, node hierarchy, skeletons, animation tracks,
  transforms, bounds, and collision geometry stay in place, so live CPU
  animation bindings remain valid.
- Provide one `PrefabPartGPUInfo` per original part, in original order, with the
  same unique mesh and material keys and morph target count. New parts may share
  the same uploaded primitive.
- The `expectedRevision` field in `PrefabGPUReplacementInfo` must match the
  cached prefab. Revisions are monotonic within an engine (including across
  cache clears), preventing a stale owner from overwriting a later registration
  of the same path.
- All descriptors are validated before anything is published or retired. If
  validation fails, the caller keeps ownership of the new uploads and the old
  aliases remain usable. On success, the engine retires the old mesh and
  material resources, updates aliases, and takes ownership of the new resources.
- After replacement, the engine rebinds live morph offsets and counts on
  existing entities and invalidates skinning scratch buffers. Animated morph
  weights, animator handles, track, time, speed, skeleton indices, and palette
  offsets remain intact.
- Default material aliases are restored by replacement. Reapply any host
  material overrides afterward.

Do not reuse buffers or material slots from old parts, because a successful
replacement retires those resources.

## Explicit glTF GPU refresh

Link `zahlen_gltf_assets` and include `<glTF/GLTFAssets.hpp>`. Keep the CPU
`Document` and the initial owning `Asset` returned by `GLTF::Upload` when you
plan to trigger explicit refreshes:

```cpp
// engine is a host-held COM::Ref<IEngine>. Check errors in production code.
auto files    = engine->Services()->Query<IAssetFileProvider>();
auto assets   = engine->Services()->Query<IAssetLibrary>();
auto document = GLTF::Read(*files, path, options);
auto asset    = GLTF::Upload(*assets, *engine->Graphics(), engine->Simulation(), *document);

// Between frames, when requesting an explicit GPU refresh:
auto rebuilt = GLTF::RebuildGPUResources(*engine.Get(), *document, *asset);
```

Always pass the original retained CPU `Document` rather than a reimport whose
nodes, skeletons, colliders, or animations may differ.

### Ownership and texture retirement

- Only the initial uploader receives `Asset::ownsResources = true`. Cache-hit
  `Asset` values do not own textures and cannot drive replacement. Keep a single
  logical owner: copying an `Asset` does not grant a second ownership right, and
  stale copies are rejected by the revision check after replacement.
- `GLTF::RebuildGPUResources` uploads fresh anonymous RGBA8 textures, meshes,
  materials, and morph storage before committing the descriptor, so a failed
  refresh cannot unload or overwrite another asset's named textures or the
  currently published images.
- On success, the owning `Asset` is updated in place and old textures are
  unloaded after the commit succeeds. On failure, unpublished GPU mesh and
  texture uploads roll back and the cached prefab revision stays intact.
  Collision geometry is untouched.
- At shutdown, despawn all entities using the prefab, call `ClearCache` (which
  invalidates live animator bindings), and unload each texture in
  `Asset::textures` via `IGraphicsDevice::UnloadTexture`. Because texture IDs
  are virtualized across resets, unloading owned IDs after a reset stays valid.

> [!WARNING]
> Failed replacement attempts do not reclaim material or morph arena space until the renderer is torn down.

> [!WARNING]
> Do not use a native mutable loader and a COM resource owner for the same virtual path at the same time, because both can mutate resource ownership.

## Controlled renderer reset

Call `IGraphicsDevice::RecreateGraphicsDevice()` between frames for a synchronous
renderer reset. The renderer recreates backend allocations beneath the existing
virtual `BufferID`, `TextureID`, and `MaterialID` handles and increments
`DeviceGeneration()`. Callers do not need to republish prefabs, cached meshes,
or UI textures after a successful reset.

> [!WARNING]
> If `RecreateGraphicsDevice()` fails, the graphics device is left unusable until your host handles recovery or exits.

## Known issues

- Headless Mesa lavapipe intermittently segfaults on repeated skinned and morph
  frame submissions, including initial unrecovered glTF frames.
- Hardware device-loss recreation and animation playback conformance remain
  untested on NVIDIA GPUs.
