# Unified `ZHLN::App` & COM Plugin ABI

Include `<App/Zahlen.hpp>`, find `ZahlenApplication`, and link
`Zahlen::Application`. `ZHLN::App` configures and runs the application host.

## Minimal Application

```cpp
#include <App/Zahlen.hpp>

int main(int argc, char** argv) {
    return ZHLN::App()
        .Title("My Game")
        .Resolution(1280, 720)
        .Main(argc, argv);
}
```

`<App/Zahlen.hpp>` is the application-layer umbrella: it pulls in `App`,
`Spawn`, `QualityPresets`, `HostRunner`, `CommandLine`, `FileSystem/Paths`, the
core engine/math/input/physics/render vocabulary, and the COM capability headers
(including `IEngine`, `IGraphicsDevice`, `IEntities`, `ISimulation`,
`IAudioDevice`, `IActionContext`, `IState`, `IServiceRegistry`, `IAssetLibrary`,
`ISceneResourceCache`, `ITextureCache`, `IAssetFileProvider`, and
`IAssetImporters`), plus common C++ vocabulary types used by the framework API.
Optional subsystems (`Camera`, `FreeCam`, `glTF`, `BSP`, `Animation`, `UI`,
etc.) remain separate includes. Query runtime services through
`engine.Services()->Query<T>()`. Library, plugin, or minimal-header callers can
still include `<App/App.hpp>` and individual `<Zahlen/COM/*.hpp>` headers
directly.

## Built-in CLI Flags

`App::Run(argv)` and `App::Main(argc, argv)` bind every scalar field of
`EngineConfig` (plus any `.WithConfig(cfg)` or `.CLI().Add(...)` bindings) and
provide:

- `--help` / `-h`, `--version`, `--print-graph [none|fxaa|smaa]`, `--debug-attach`
- `--fps-limit <N>` — cap frame rate in frames per second (`0` means unlimited)
- `--frames <N>` — stop after `N` completed frames (`0` means unlimited)
- `--capture <path.png>` — read back the primary window and write a PNG after
  `--frames` completed frames (defaults to `1` when `--frames` is omitted), then
  exit
- `--plugin <name|path>` — dynamically load an `IAppLayer` shared library
  (repeatable, preserving registration order)

Calling `app.Run()`, `app.Run(update)`, `app.Main()`, or `app.Main(update)` (as
well as passing an empty argument span) bypasses CLI parsing and runs with the
builder's configured `EngineConfig`, layers, and plugins. The CLI runner
(`ApplicationCLI.cpp`), engine CLI parser (`HostRunnerCLI.cpp`), and
`LoadPlugin` manifest-registry resolver (`ApplicationPlugins.cpp`) live in
separate translation units, so binaries that omit `argc`/`argv` and
`LoadPlugin()` do not pull `CommandLine`, `Screenshot`, or the plugin manifest
registry from the static archives, and manifest discovery runs only when at
least one named plugin is requested (either via `LoadPlugin()` or `--plugin`).

## Layers and Dynamic `IAppLayer` Plugins

C++ layers registered with `.AddLayer(layer)` can implement any subset of
`Start(IEngine&)`, `Tick(IEngine&, float dt)`, `BeforeRender(IEngine&, float dt)`,
`AfterTick(IEngine&)` (or `AfterTick(IEngine&, float dt)`), and `Stop(IEngine&)`,
returning `void` or `std::expected<void, COM::Error>`.

Dynamically loaded plugins (`<Zahlen/COM/IPlugin.hpp>`) implement
`ZHLN::IAppLayer` (and optionally additional COM capability interfaces via
`COM::Implements<Impl, IAppLayer, ISecondary...>`) and define the by-value
`CreateAppLayerRaw` factory declared in that header. In the same source file,
include `<Zahlen/Core/COM/Contract.hpp>` and specialize the ABI export macro
(`EntryPointWitness`) so the loader can verify the plugin's compiled signature:

```cpp
template <>
ZHLN_EXPORT void ZHLN::COM::EntryPointWitness<&ZHLN::COM::CreateAppLayerRaw>::Seal() noexcept {}
```

Each plugin must export that matching `EntryPointWitness` specialization and
ship a companion `zahlen_plugin_<name>.manifest.toml` declaring its name,
library stem, API version (`api = 1`), dependencies (`requires` and
`optional_requires`), and hot-reload setting.

Loading failures map to specific `AppError` values:

- `AppError::PluginAbiMismatch` — the ABI export symbol is missing or
  incompatible, so rebuild the plugin against the installed toolchain.
- `AppError::PluginChainRejected` — the factory rejected the configuration chain
  it received (such as an unsupported or duplicate extension, or a null or
  invalid config node).
- `AppError::SubsystemFailure` — any other factory error. `Application` writes
  the factory's own error code to the log before returning.
- `AppError::PluginNotFound`, `PluginLoadFailed`, or `PluginSymbolMissing` — a
  required plugin library could not be found, loaded, or resolved.

Registration helpers on `App`:

- `app.AddPlugin(COM::Ref<IAppLayer>)` attaches an in-process COM layer
  (including one opened directly with `SharedLibrary::OpenPlugin` and cast to a
  secondary COM interface).
- `app.LoadPlugin("freecam", COM::InChain(FreeCam::Component{...}))` loads a
  required plugin (`required = true` by default; `libzahlen_plugin_<name>.so`/`.dylib`/`.dll`
  or an explicit path) and resolves required manifest dependencies automatically
  (for example, `"scene"`, `"gltf"`, `"bsp"`, and `"terrain"` require `"assets"`,
  and `"animation"` requires `"character_controller"` and `"assets"`). Calling
  `LoadPlugin` again with the same `spec` replaces the earlier request in place.
  `App` always loads `"assets"` first as a strictly required invariant (failing
  immediately with `AppError::PluginNotFound (assets)` if missing, without
  calling into the manifest registry when no other named plugin is requested),
  so callers do not write `.LoadPlugin("assets")` unless supplying a custom
  config chain or replacement `*plugin_assets*` library path.
- `app.LoadPlugin("freecam", nullptr, /*required=*/false)` searches
  `ZHLN_PLUGIN_PATH`, next to the executable, `../lib`, and
  `<engine-lib>/zahlen/plugins`, and skips the plugin when the library file is
  absent.

### Built-in runtime plugins

Plugins built with `zahlen_add_plugin`:

- **Lifecycle layers (installed with toolchain packages):**
  `zahlen_plugin_freecam` (`FreeCam::Component`),
  `zahlen_plugin_screenshot` (`Screenshot::PluginConfig`),
  `zahlen_plugin_character_controller`, and
  `zahlen_plugin_animation` (`requires = ["character_controller", "assets"]`).
- **Lifecycle layers exposing secondary COM interfaces (installed with toolchain
  packages):**
  `zahlen_plugin_assets` (registers `IAssetLibrary`, `ISceneResourceCache`, and
  `ITextureCache` on `IEngine::Services()`),
  `zahlen_plugin_scene` (registers `Scene::ISceneService` via
  `<Scene/ISceneService.hpp>` on `IEngine::Services()`, `requires = ["assets"]`),
  `zahlen_plugin_terrain` (`Terrain::ITerrainLayer` via `<Terrain/ITerrainLayer.hpp>`,
  `requires = ["assets"]`),
  and `zahlen_plugin_vfx` (`VFX::IVfxLayer` via `<VFX/IVfxLayer.hpp>`).
- **Asset and external-service plugins:**
  `zahlen_plugin_gltf` (`IAssetImporter`, in `ZahlenGLTF`, `requires = ["assets"]`),
  `zahlen_plugin_bsp` (`IAssetImporter`, in `ZahlenBSP`, `requires = ["assets"]`),
  `zahlen_plugin_svg` (`SVG::ISvgRasterizer`),
  `zahlen_plugin_http` (`HTTP::IHttpClient`),
  `zahlen_plugin_discord_rpc` (`Discord::IPresenceClient`), and
  `zahlen_plugin_interaction` (`IAppLayer`).

During shutdown, `App` calls `Stop` and `OnStop` in reverse registration order
while `IEngine` is still alive, destroys all layer objects (releasing
`Ref<IAppLayer>`), destroys `IEngine`, and then closes plugin `SharedLibrary`
handles.

## Optional immediate-mode UI

To render immediate-mode Clay panels, find `ZahlenUI`, link `Zahlen::UI`, and
include `<UI/HostUI.hpp>`. Construct `HostUI(engine)` inside your layer's
`Start`, call `ui.BeginFrame()` and `ui.Submit(...)` in `Tick`, and destroy
`HostUI` in `Stop` before `IEngine` shuts down.
