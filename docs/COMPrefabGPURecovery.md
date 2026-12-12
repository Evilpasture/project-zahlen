# Host-driven prefab GPU replacement and glTF recovery

`IAssetLibrary::ReplacePrefabGPUResources` accepts a fixed-layout
`PrefabGPUReplacementInfo` chain node and returns a new revision number. It
replaces only GPU resources in place without registering a new prefab or
reloading CPU asset data.

## Contract and validation

Call `ReplacePrefabGPUResources` only between frames on the host engine thread.

- The cached `ModelPrefab`, node hierarchy, skeletons, animation tracks,
  transforms, bounds, and collision geometry stay in place, so live CPU
  animation bindings remain valid.
- Provide one `PrefabPartGPUInfo` per original part, in original order, with the
  same unique mesh and material keys and morph target count. New parts may share
  the same uploaded primitive.
- The supplied device generation must match the engine's current generation, and
  the expected revision must match the cached prefab. Revisions are monotonic
  within an engine (including across cache clears), so a stale resource owner
  cannot overwrite a later registration of the same path.
- All descriptors are validated before anything is published or retired. If
  validation fails, the caller keeps ownership of the new uploads and the old
  aliases remain usable. On success, the engine retires the old mesh and
  material resources, updates aliases, and takes ownership of the new resources.
- After replacement, the engine rebinds live morph offsets and counts on
  existing entities and invalidates skinning scratch buffers. Animated morph
  weights, animator handles, track, time, speed, skeleton indices, and palette
  offsets are preserved.
- Joint palettes are not copied back from the previous GPU device. Run the
  normal animation step or call `IGraphicsDevice::UpdateJointMatrices` to
  republish CPU pose matrices before the next frame.
- Default material aliases are restored by replacement. If your host applies
  material overrides, reapply them afterward. You remain responsible for any
  resources you own outside the prefab's default material set.

Do not reuse buffers or material slots from old parts, because a successful
replacement retires those resources.

## glTF recovery workflow

Link `zahlen_gltf_assets` and include `<glTF/GLTFAssets.hpp>`. Keep the CPU
`Document` and the initial owning `Asset` returned by `GLTF::Upload`:

```cpp
// engine is a host-held COM::Ref<IEngine>. Check errors in production code.
auto files    = engine->Services()->Query<IAssetFileProvider>();
auto assets   = engine->Services()->Query<IAssetLibrary>();
auto document = GLTF::Read(*files, path, options);
auto asset    = GLTF::Upload(*assets, *engine->Graphics(), engine->Simulation(), *document);
// Spawn entities, retain IDs, and run your normal host loop.

// Before the next animation or render step:
if (asset->deviceGeneration != engine->Graphics()->DeviceGeneration()) {
    auto rebuilt = GLTF::RebuildGPUResources(*engine.Get(), *document, *asset);
    if (!rebuilt) {
        // Stop rendering this asset and handle or retry the error.
    }
}
```

You can also call `GLTF::RebuildGPUResources` explicitly for a same-device
refresh. Always pass the original retained CPU `Document` rather than a reimport
whose nodes, skeletons, colliders, or animations may differ. Recovery needs no
disk I/O, cache clear, or new prefab registration.

### Ownership and texture retirement

- Only the initial uploader receives `Asset::ownsResources = true`. Cache-hit
  `Asset` values do not own textures and cannot drive recovery. Keep a single
  logical owner: copying an `Asset` does not grant a second ownership right, and
  stale copies are rejected by the revision check after replacement.
- `GLTF::RebuildGPUResources` uploads fresh anonymous RGBA8 textures, meshes,
  materials, and morph storage before committing the descriptor, so a failed
  rebuild cannot unload or overwrite another asset's named textures or the
  currently published images.
- On success, the owning `Asset` is updated in place. For a same-device refresh,
  old textures are unloaded only after the commit succeeds. On failure,
  unpublished GPU mesh and texture uploads roll back and the cached prefab
  revision stays intact. Collision geometry is untouched.
- At shutdown, despawn all entities using the prefab, call `ClearCache` (note
  that `ClearCache` invalidates live animator bindings), and then unload the
  current `Asset`'s texture manifest using its owning device generation.

> [!WARNING]
> After device recreation, discard old texture IDs without unloading them through the new device. Texture IDs are renderer-scoped and may be reused by current-generation resources, so unloading an old-generation manifest can destroy live textures.

> [!WARNING]
> Failed replacement attempts do not reclaim material or morph arena space until the renderer is torn down.

> [!WARNING]
> Do not use a native mutable loader and a COM resource owner for the same virtual path at the same time, because both can mutate resource ownership.

## Controlled renderer reset

Call `IGraphicsDevice::RecreateGraphicsDevice()` between frames for a synchronous
renderer reset. On success, `DeviceGeneration` advances and prefab GPU readiness
is cleared, so your host should republish assets and UI before the next frame.
Engine-detected device loss follows the same path, which your host detects by
polling `DeviceGeneration`.

> [!WARNING]
> If `RecreateGraphicsDevice()` fails, the graphics device is left unusable until your host handles recovery or exits.

## Known issues

- Headless Mesa lavapipe intermittently segfaults on repeated skinned/morph
  frame submissions, including initial unrecovered glTF frames.
- Hardware device-loss recovery and animation-playback conformance have not yet
  been validated on NVIDIA GPUs.
