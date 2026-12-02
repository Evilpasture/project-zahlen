# From an empty host to a first scene

This tutorial continues from the host in the [consumer setup guide](CONSUMING.md).
It adds game logic as an application layer.

## 1. Start from the sample

Copy [`samples/FirstGameSample.cpp`](../samples/FirstGameSample.cpp) from the
release tag matching your installed engine to your game directory as `main.cpp`.
The sample creates a floor, a falling box, and a static sensor volume, attaches
`CameraFollowComponent` to track the box, logs when the box enters the trigger
volume, and closes on Escape.

Rebuild and run:

```sh
cmake --build build
./build/my-game
```

You should see a blue box fall onto a gray plane under a lit sky. Escape or
closing the window exits. To inspect a frame without a window, run
`./build/my-game --headless --frames 120 --capture frame.png`; the PNG is
written relative to the working directory. Headless still needs a suitable
Vulkan driver; see [requirements](REQUIREMENTS.md). For available options run
`./build/my-game --help`.

## 2. Understand where your code goes

`App` creates and owns the engine and runs the loop. `AddLayer(Game{})` stores a
copy/move of your layer; its fields persist across frames. `Start` is called once
after engine creation. `Tick` is called after events are pumped and before the
simulation/render frame; `dt` is in seconds. Put per-frame game logic there,
not in a new loop around `Main`. You can also implement `BeforeRender`,
`AfterTick`, and `Stop` when needed. Layers start and tick in registration order
and stop in reverse order while the engine still exists. See
[App lifecycle and errors](COMApp.md#layers-and-dynamic-comiapplayer-plugins)
for supported signatures and error returns.

The separate capability headers are needed where their methods are called:
`IEntities` manages entities and components, `IAssetLibrary` loads and spawns
assets, `ISimulation` runs physics queries and reads contact/trigger events,
`IGraphicsDevice` controls graphics settings, and `IActionContext` reads input.
`IEngine` provides the capability accessors. Borrowed engine/capability pointers
remain valid for the app lifetime. Layers release owned resources in `Stop`.

## 3. Make it yours

* **Change the scene:** `SpawnBox` takes *half* extents plus any combination of
  orthogonal spawn slices (`COM::SpawnPose`, `COM::SpawnPhysicsDesc`,
  `COM::ColorOverride`, `COM::RoughnessOverride`, `COM::MetallicOverride`, `MaterialID`,
  `COM::MaterialConfig`, `Physics::Sensor`,
  `Physics::CollisionFilter`). Passing `COM::SpawnPhysicsDesc{}` enables physics
  (static by default; `.isStatic = false` makes a dynamic body) so the floor and
  falling box interact through the simulation; omitting `SpawnPhysicsDesc`
  creates a visual-only entity unless `Physics::Sensor{}` is present. Passing
  `Physics::Sensor{}` creates a non-solid trigger volume (`SensorComponent` when
  static) whose overlaps are reported per frame through
  `ISimulation::TriggerEvents()`. Raycasts and shape casts skip sensor bodies;
  overlap queries still include them. The convenience spawn methods return an
  invalid `Entity{}` on failure; the lower-level `SpawnPrimitive` returns a result
  with an error.
* **Keep game state:** add fields to `Game`, such as elapsed time or an entity
  handle, set them in `Start`, and use them in `Tick`. Before using a retained
  handle, check `engine.Entities()->IsAlive(handle)`. Use `Get<T>`, `Patch<T>`,
  `Attach<T>` and `Despawn` through `IEntities`; check pointer/bool results.
  Consumer-defined components must be standard-layout and trivially copyable;
  they are data, not automatically running systems. Engine component definitions
  are in `Zahlen/Engine/Components.hpp`.
* **Read input:** `KeyPressed` is an edge, while `KeyDown` tests held state.
  Both take a player seat; the example uses `kPrimarySeat`. For configurable
  bindings, see `IActionContext.hpp` and
  [runtime controls](COMRuntimeControls.md). Headless capture is not an
  interactive input test.
* **Control the camera:** `Camera::LookAt` aims a camera at a world-space point
  and clamps pitch to `[-89, 89]` degrees. Attaching `CameraFollowComponent` to
  a camera entity updates its position and orientation each frame from the
  target entity's transform without loading an input plugin. For interactive fly
  controls, append `.TryLoadPlugin("freecam")` before `.Main`; when installed,
  it uses WASD, right mouse look and Shift sprint. See
  [plugin loading](COMApp.md#layers-and-dynamic-comiapplayer-plugins) for search
  paths and required plugins.
* **Load assets:** append `.LoadPlugin("gltf")` before `.Main` so the glTF
  importer plugin registers with `IAssetLibrary` on startup, then call
  `engine.Assets()->SpawnPrefab("models/crate.glb", COM::SpawnPose{.position = {0.0, 1.0, 0.0}})` or
  `engine.Assets()->LoadPrefab("models/crate.glb")`. For explicit CPU document
  inspection and GPU recovery, see
  [glTF CPU documents and capability authoring](COMGLTFAssets.md). Optional
  modules need their own installed packages and CMake dependencies.

For a larger working example with camera, physics, input and audio, read
[`app/main.cpp`](../app/main.cpp). The [documentation index](README.md) lists
other capability guides. For setup, runtime library lookup and deployment
caveats return to [Consuming Zahlen](CONSUMING.md).
