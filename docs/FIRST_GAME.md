# From an empty host to a first scene

This tutorial continues from the host in the [consumer setup guide](CONSUMING.md)
and adds game logic as an application layer.

## 1. Start from the sample

Copy [`samples/FirstGameSample.cpp`](../samples/FirstGameSample.cpp) from the
release tag matching your installed engine into your game directory as
`main.cpp`. The sample creates a floor, a falling box, and a static sensor
volume, attaches `CameraFollowComponent` to track the box, logs when the box
enters the trigger volume, and exits on Escape.

Rebuild and run:

```sh
cmake --build build
./build/my-game
```

You should see a blue box fall onto a gray plane under a lit sky. Press Escape
or close the window to exit. To render a frame without a window, run
`./build/my-game --headless --frames 120 --capture frame.png`, which writes the
PNG relative to the working directory. Headless runs still require a compatible
Vulkan driver (see [Requirements](REQUIREMENTS.md)). Run `./build/my-game --help`
for all available flags.

## 2. Understand where your code goes

`App` creates and owns the engine and runs the main loop. `AddLayer(Game{})`
stores your layer by value so its fields persist across frames. `Start` runs
once after engine creation. `Tick` runs each frame after window events are
pumped and before simulation and rendering, with `dt` in seconds. Put per-frame
game logic inside `Tick` rather than writing your own loop around `Main`.

You can also implement `BeforeRender`, `AfterTick`, and `Stop` when needed.
Layers start and tick in registration order, and they stop in reverse order
while the engine is still alive. See
[App lifecycle and errors](COMApp.md#layers-and-dynamic-iapplayer-plugins) for
supported signatures and error returns.

Include each capability header where you call its methods:

* `IEntities` manages entities and components.
* `ISimulation` runs physics queries and reads contact and trigger events.
* `IGraphicsDevice` controls graphics settings.
* `IActionContext` reads input.
* `IServiceRegistry` queries optional services such as `IAssetLibrary`,
  `ISceneResourceCache`, and `ITextureCache`.

`IEngine` exposes the core capability accessors. Borrowed engine and capability
pointers stay valid for the lifetime of the app. Release any resources your
layer owns in `Stop`.

## 3. Make it yours

* **Change the scene:** `ZHLN::SceneSpawner::Static` and `Dynamic`
  (`<Toolkit/SceneSpawn/SceneSpawn.hpp>`) spawn primitives from `PrimitiveRecipe`
  (half-extents for boxes, extents for planes). They infer a matching `Physics::`
  shape when omitted (or take an explicit shape override) and default to
  `MeshOptions` and `MaterialConfig::Basic()`. When `zahlen_plugin_assets`
  (`ISceneResourceCache`) is not loaded, `SceneSpawner` owns and deduplicates
  fallback GPU handles itself and resets them automatically across device
  generations. Passing `Physics::Sensor{}` creates a non-solid trigger volume
  (`SensorComponent` when static) whose overlaps are reported per frame through
  `ISimulation::TriggerEvents()`. Raycasts and shape casts skip sensor bodies,
  while overlap queries include them.
* **Keep game state:** add fields to `Game`, such as elapsed time or an entity
  handle, initialize them in `Start`, and read or update them in `Tick`. Check
  `engine.Entities()->IsAlive(handle)` before using a retained handle. Use
  `Get<T>`, `Patch<T>`, `Attach<T>`, and `Despawn` through `IEntities`, and
  check pointer or boolean results. Consumer-defined components must be
  standard-layout and trivially copyable because they are plain data and do not
  register automatic systems. Engine component definitions live in
  `Zahlen/Engine/Components.hpp`.
* **Read input:** `KeyPressed` reports an edge transition, while `KeyDown` tests
  held state. Both take a player seat (`kPrimarySeat` in the example). For
  configurable bindings, see `IActionContext.hpp` and
  [runtime controls](COMRuntimeControls.md). Headless capture does not accept
  interactive input.
* **Control the camera:** `Camera::LookAt` aims a camera at a world-space point
  and clamps pitch to `[-89, 89]` degrees. Attaching `CameraFollowComponent` to
  a camera entity updates its position and orientation each frame from the
  target entity's transform without requiring an input plugin. For interactive
  fly controls, append `.TryLoadPlugin("freecam")` before `.Main`. When
  installed, it provides WASD movement, right-mouse look, and Shift sprint. See
  [plugin loading](COMApp.md#layers-and-dynamic-iapplayer-plugins) for search
  paths and required plugins.
* **Load assets:** load `"assets"` (`zahlen_plugin_assets`) and `"gltf"`
  (`zahlen_plugin_gltf`) before `.Main`, query `IAssetLibrary` from
  `engine.Services()`, and call `app.LoadPrefab(engine, "models/crate.glb")`
  followed by `assets->Instantiate(*hash, Physics::Pose{.position = {0.0, 1.0, 0.0}})`.
  For explicit CPU document inspection and GPU recovery, see
  [glTF CPU documents and capability authoring](COMGLTFAssets.md). Optional
  packages require their own `zpkg` install and CMake dependencies.

For a larger working example with camera, physics, input, and audio, read
[`app/main.cpp`](../app/main.cpp). The [documentation index](README.md) lists all
other capability guides. For installation, runtime library lookup, and
deployment details, return to [Consuming Zahlen](CONSUMING.md).
