# Scene documents and host orchestration

Link `zahlen_scene` (`Zahlen::Scene`) and include `<Scene/Scene.hpp>`, or load
`zahlen_plugin_scene` (`libzahlen_plugin_scene.so`) and query
`Scene::ISceneService` (`<Scene/ISceneService.hpp>`) from `IEngine::Services()`.
This package handles scene storage, instantiation, validation, and extraction.

## Instantiation and extraction

`Scene::Instantiate` accepts either `IEngine&` or the four capability interfaces
`IEntities`, `IAssetLibrary`, `IGraphicsDevice`, and `ISimulation`.

Decode and upload all referenced prefab sources before instantiating a document
(using your glTF or BSP asset library), and keep their `Asset` manifests for GPU
recovery and texture cleanup. Naming a prefab in a document does not trigger
file loading. Call `Scene::Validate` to check shape and body kinds, light types,
and cached GPU readiness before modifying the scene.

```cpp
// Run between frames, outside Tick and concurrent ECS writes.
auto document = ZHLN::Tools::ReadSceneDocument(scenePath); // optional tools library
if (!document) return;

// Upload each prefab source referenced by the document first, retaining its
// Document and owning Asset as needed.
auto assets = engine.Services()->Query<ZHLN::IAssetLibrary>();
if (!ZHLN::Scene::Validate(assets.Get(), *document)) return;

engine.ClearScene();
auto instance = ZHLN::Scene::Instantiate(engine, *document);

// Later, between frames:
auto saved = ZHLN::Scene::Extract(engine);
// Serialize saved via TOML or Lua to your chosen output path.
```

- **Primitives:** `Scene::Instantiate` generates geometry through
  `GeometryPrimitives`, uploads it with `MeshUpload`, and composes entities via
  `IEntities`. When `zahlen_plugin_assets` is loaded, mesh and material
  references are acquired from `ISceneResourceCache` and bound to their
  entities; otherwise the instance's `ResourceScope` owns its direct uploads.
- **Cameras, environment, and lights:** Applied through engine components and
  graphics settings. Lights preserve spot cone angles along with pinned and
  baked flags.
- **Prefabs:** Spawn using cached identity and composable spawn structs
  (`SpawnPose`, `SpawnPhysicsDesc`, `MaterialID` or `MaterialConfig`, and
  `SpawnLightingDesc`). Kinematic prefabs get a single root box collider sized
  from the union of part-local AABBs (`GetPrefabBounds(hash)`), rather than one
  body per visual part.
- **Ownership and rollback:** `Scene::Instance` holds spawned entity IDs plus
  `fallbackResources` (`ResourceScope`), which stays empty when
  `ISceneResourceCache` is loaded and otherwise keeps fallback GPU handles alive
  until the `Instance` (or transferred scope) is destroyed or reset. If
  instantiation fails partway through, newly recorded entities are despawned
  through `IEntities` (deferred cleanup). Entities marked `PendingDestroy` and
  runtime entities without scene provenance are excluded from extraction.

## Extraction fidelity

`zahlen_scene` attaches a trivially copyable `Scene::AuthoringComponent` through
the consumer-component API to preserve material, body, start-asleep, draw-layer,
and ambient-cube values on prefab roots that have no `MeshComponent`. Extraction
includes logic-only entities and both spot-cone angles. Mesh-bearing entities
read live PBR and material values through capabilities.

A scene document is not a lossless ECS snapshot. Persist runtime-only entities,
per-part custom material overrides, animation playback state, and custom game
components separately. Prefab roots keep their authored material settings
instead of flattening distinct per-part edits. `Name` and `SceneSource` strings
follow the engine's fixed length limits.

## Primitive BLAS generation

`ZHLN::MeshOptions` and `Scene::InstantiateOptions` default to
`buildBLAS = true`, while `IGraphicsDevice::UploadMesh` defaults to `false`. For
raster-only scenes, pass `{.buildBLAS = false}` explicitly. The ownership
component records this setting so renderer recreation reproduces the same build
choice.

## Document parsing and replacement

The optional `zahlen_scene_documents` library provides engine-free
`ReadSceneDocument(path)` (TOML and Lua when enabled) and
`LoadSceneDocument(engine, path, options)`.

Read errors, parse errors, and failed preflight checks leave the existing world
intact. Once preflight succeeds, `LoadSceneDocument` clears the old world and
instantiates the new one. If an allocation fails during instantiation, the
partial replacement is cleared to an empty world rather than restoring the
previous one. If you need transactional replacement, stage the load yourself.

> [!WARNING]
> Failed instantiation does not reclaim material or morph arena space until renderer teardown, and entity rollback does not undo custom decorator side effects.

## Known issues

- Headless Mesa lavapipe has intermittent failures on skinned and morph frame
  submissions.
