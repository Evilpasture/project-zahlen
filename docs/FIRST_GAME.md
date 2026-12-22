# From an empty host to a first scene

This tutorial continues from the host in the [consumer setup guide](CONSUMING.md)
and adds game logic as an application layer.

## 1. Start from the sample

Copy [`samples/FirstGame.cpp`](../samples/FirstGame.cpp) from the
release tag matching your installed engine into your project as `src/main.cpp`
(or `main.cpp` if your `zahlen.toml` lists it there). The sample creates a
floor, a falling box, and a static sensor volume, attaches
`CameraRig::TargetComponent` to track the box, logs when the box enters the
trigger volume, and exits on Escape.

Rebuild and run:

```sh
zahlen run
```

If you maintain your own `CMakeLists.txt` without `zahlen`, run
`cmake --build build` and `./build/my-game` instead.

You should see a blue box fall onto a gray plane under a lit sky. Press Escape
or close the window to exit. To render a frame without a window, run
`zahlen run -- --headless --frames 120 --capture frame.png`, which writes the PNG
relative to the working directory. Headless runs still require a compatible
Vulkan driver (see [Requirements](REQUIREMENTS.md)). Run `zahlen run -- --help`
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

* **Change the scene:** Build primitive vertex streams with
  `ZHLN::GeometryPrimitives`, upload them with `ZHLN::MeshUpload`, and compose
  transforms, meshes, and physics-body components through `IEntities` and
  `ISimulation`. When the assets plugin is loaded, acquire shared mesh and
  material references through `ISceneResourceCache` and attach
  `AssetResourceBindingComponent`; otherwise keep uploaded buffers/materials in
  a `ResourceScope` for the lifetime of their entities. Passing
  `Physics::Sensor{}` when creating a static body makes a non-solid trigger
  volume whose overlaps are reported through `ISimulation::TriggerEvents()`.
* **Keep game state:** add fields to `Game`, such as elapsed time or an entity
  handle, initialize them in `Start`, and read or update them in `Tick`. Check
  `engine.Entities()->IsAlive(handle)` before using a retained handle. Use
  `Get<T>`, `Patch<T>`, `Attach<T>`, and `Despawn` through `IEntities`, and
  check pointer or boolean results. Consumer-defined components must be
  standard-layout and trivially copyable because they are plain data and do not
  register automatic systems. Engine component definitions live in
  `Zahlen/Engine/Components.hpp`.
* **Read input:** `KeyPressed` reports an edge transition, while `KeyDown` tests
  held state. Neither takes a player seat: queries resolve to the active seat (whoever pressed something last) inside the engine. For
  configurable bindings, see `IActionContext.hpp` and
  [runtime controls](COMRuntimeControls.md). Headless capture does not accept
  interactive input.
* **Control the camera:** `Camera::LookAt` aims a camera at a world-space point
  and clamps pitch to `[-89, 89]` degrees. Attaching `CameraRig::TargetComponent` to
  a camera entity updates its position and orientation each frame from the
  target entity's transform without requiring an input plugin. For interactive
  fly controls, append `.LoadPlugin("freecam", nullptr, false)` before `.Main`. When
  installed, it provides WASD movement, right-mouse look, and Shift sprint. See
  [plugin loading](COMApp.md#layers-and-dynamic-iapplayer-plugins) for search
  paths and required plugins.
* **Load assets:** `App` guarantees `"assets"` (`zahlen_plugin_assets`) is
  loaded before any layer starts, so you do not need to call
  `.LoadPlugin("assets")`. Add `.LoadPlugin("gltf")` before `.Main` for runtime
  glTF/GLB import, query `IAssetLibrary` from
  `engine.Services()`, and call `app.LoadPrefab(engine, "models/crate.glb")`
  followed by `assets->Instantiate(*hash, Physics::Pose{.position = {0.0, 1.0, 0.0}})`.
  For explicit CPU document inspection and GPU recovery, see
  [glTF CPU documents and capability authoring](COMGLTFAssets.md). Optional
  packages require their own `zahlen` install and CMake dependencies.

For a larger working example with camera, physics, input, and audio, read
[`app/exec/main.cpp`](../app/exec/main.cpp). The [documentation index](README.md) lists all
other capability guides. For installation, runtime library lookup, and
deployment details, return to [Consuming Zahlen](CONSUMING.md).
