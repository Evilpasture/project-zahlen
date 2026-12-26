# Zahlen Engine Architecture

This document provides a technical overview of Project Zahlen's architecture, mathematical conventions, frame loop execution order, deferred render graph topology, scripting IPC protocol, asset pipeline, and Three.js porting guidelines.

---

## 1. Core Principles

* **C++26 static reflection (`std::meta`)** supplies metadata used by ECS,
  serialization, and scripting bindings.
* **Containers and allocation**: `ZHLN::Array`, `HashMap`, `SkipList`, and
  `MemoryPool` provide engine storage. Allocation and synchronization behavior
  depend on the container and operation; this is not an engine-wide
  allocation-free guarantee.
* **PIMPL boundaries**: Public context and window APIs hide Vulkan and Jolt
  implementation details. The kernel resolves presentation targets through
  `PlatformHost`; callers acquire attachments through
  `Kernel::AcquireTarget()`/`Engine::AcquireTarget()`. Configure-time checks in
  `configure/check_pimpl_encapsulation.py` enforce the accessor and friendship
  restrictions on the window/platform headers.
* **Fiber Task Scheduler**: Cooperative, multi-threaded stackful fibers (`ZHLN::TaskSystem`) drive parallel system updates and worker thread GPU command recording.

---

## COM migration policy

* Freeze the public method surface of `Engine`. New engine capabilities must be
  designed on `include/Zahlen/COM/` first; `Engine` is a transitional internal
  implementation, not the extension API.
* Preserve `Core/COM/{IObject,Reflect,ItaniumMangle,Chain,Ref,Types}.hpp`: this migration changes
  capabilities and their consumers, not the object protocol.
* Complete internal ownership cleanups before expanding COM. Do not add new
  consumers of `Engine::GetInternalRegistry()` or `Engine::Commands()` outside
  `src/Engine/`; use entity capabilities and scheduled command buffers instead.
* `RagdollManager` (inside `PhysicsContext::Impl`) owns per-ragdoll articulation
  state alongside each `JPH::Ragdoll` instance under its mutex;
  `ArticulationSystem` is a stateless scheduled adapter over `PhysicsContext`.

## 1.1 State Ownership & Architectural Constraints

Zahlen is data-oriented, which is a statement about how data is laid out and accessed -- not a rule that every value must be an ECS component. **ECS owns scene state: things there are many of, keyed by entity.** **Subsystems own their own state: things there is exactly one of.** `RenderContext` owns pipeline configuration, `InputContext` owns input, `AudioContext` owns audio. A singleton component is a global variable with extra indirection, and it pushes configuration through the registry for no benefit.

### Strict Development Rules

#### 1. State Lives With Its Owner
* **Per-entity state belongs in `ZHLN::Components`** as POD structs, accessed via `reg.Get<Component>()` or `reg.GetRawArray<Component>()`. That is what the registry is for and where it pays off.
* **Single-instance state belongs to the subsystem that owns it**, as ordinary members of a stateful class. Pipeline configuration lives on `RenderContext`, input on `InputContext`, audio on `AudioContext`.
* The test is simply *how many of these are there?* If the answer is one, a component is the wrong container: it costs a lookup, invites a second copy, and makes external hosts mutate the registry to change a setting.

#### 2. The $N$-Concurrent Rule
* **Every feature MUST support $N$ simultaneous instances out of the box.**
* Hardcoding single-instance state assumes a feature will only happen once. By making state an ECS Component attached to an `Entity`, the engine automatically supports 1, 100, or 10,000 instances in contiguous memory without state collisions.

#### 3. Pure System Functions
* Logic MUST be written as pure, stateless system functions (`void SystemName(Engine& engine, float dt)`).
* Systems MUST NOT store internal state across frames in function-local statics. Per-entity memory belongs in a Component; single-instance memory belongs to the owning subsystem, which is a real object with a lifetime, not a hidden static.

#### 4. External Resource Lifecycle
* Components store plain generational IDs. Physics, audio, articulation and rendering do **not** keep entity-owner ledgers or poll ECS liveness. The registry has no removal observers.
* In an Engine scene, `DespawnEntity(engine, entity)` marks the hierarchy with `Components::PendingDestroy`; the Engine's main ECB also marks instead of destroying. The `SceneCleanup` scheduler step runs after `MainECBPlayback` and before camera/rendering. It queries intact components, collects physics IDs for one `PhysicsContext::DestroyBodies(span)` call under one shadow lock, releases other owned resources (including registered VFX cleanup passes), then calls `Registry::Destroy` on the marked entities. Bodies finish retiring on the next physics step.
* Raw `Registry::Destroy` and `Registry::Clear` remain **immediate, data-only** primitives. Generic ECBs (including standalone `World` ECBs) likewise destroy immediately; only the Engine opts its ECB into deferred destruction. Never use raw destruction on an Engine scene with external-resource components: use `DespawnEntity` and `Engine::ClearScene` instead. `Engine::ProcessPendingDestroy` allows an explicit synchronous cleanup before the next frame. Standalone registries must explicitly release their owned resources before raw removal/clear (e.g. `PrefabFactory::ReleaseOwnedMeshes` and `TerrainSystem::ReleaseTerrainData`).
* Use `IEntities::Attach<T>` and `IEntities::Detach<T>` (`<Zahlen/COM/IEntities.hpp>`) for replacement or removal of resource-owning components. Core ECS component policies retire replaced or detached GPU, physics, and audio handles, and `IEntityLifecycle` (`<Zahlen/COM/IEntityLifecycle.hpp>`) dispatches teardown notifications to registered runtime services.

#### 5. Environment & Global State Isolation
* Systems modifying global engine state (e.g., Post-Processing, Exposure, Sky Gradients) MUST NOT overwrite global base values.
* Patch only the fields your system owns through `Graphics().ApplySettings(ZHLN::Render::...)` (and read individual keys with `Graphics().GetSetting<ZHLN::Render::...>()`). There is no global settings entity, and sparse patches never overwrite sibling fields.

---

## 1.2 Core and Optional-Layer Boundaries

`src/`, `include/`, and the existing top-level `modules/` directory
form the **Core Engine**. The public `app/include/App/{App,AppOutcome,HostRunner}.hpp`
headers are owned and published by `zahlen_application` / `zahlen_host_runner`,
not `zahlen_engine`; their `#include <App/...>` spellings are host-layer.
Generic reflected CLI/env binding (`ZHLN::CLI::Parser`, `ZHLN::CLI::LoadEnv`)
lives in `extensions/CommandLine` (`zahlen_command_line`), independent of `App`
and `EngineConfig`. The `modules/` directory
is reserved for the engine's C++ module interfaces; it is not a catch-all for
additional subsystems. Optional code is organized by architectural role instead:

| Root | Owns | Examples |
| :--- | :--- | :--- |
| `plugins/` | Asset formats, serializers, importers, and codecs | `glTF/`, `json/`, `toml/`, `Fonts/`, `SVG/`, `AssetCooking/` |
| `extensions/` | Reusable engine subsystems and network/platform I/O | `Animation/`, `Camera/`, `Scripting/`, `UI/`, `VFX/`, `net/Network/`, `net/HTTP/`, `net/RemoteAsset/`, `net/GitHub/` |
| `gameplay/` | Generalized domain-specific systems | `ALife/`, `Interaction/`, `FallbackScene/` |
| `app/exec/ProjectLight/` | The policy of one shipped client: its object graph, protocol client, Lua bindings and entrypoint | `DataModel/`, `ProjectLightClient/`, `LuaBindings/` |

`app/exec/` separates concrete executable entrypoints (`main.cpp`, `Cube.cpp`,
`UIEditor.cpp`, `LuaSandboxMain.cpp`) and single-client helpers from the
reusable host libraries (`zahlen_host_runner`, `zahlen_application`, and
`app/include/App/`) at the top of `app/`. `app/exec/ProjectLight/` groups the
canonical stable-ID `DataModel`, the Lua bindings over it, and the native
ProjectLight client that adapts the existing server protocol -- together with
the client's own entrypoint. It sits under `app/exec/` and not `gameplay/`
because it is not a generalized gameplay construct: one shipped application
composes it, and no reusable subsystem may be written against it.
The ProjectLight-specific MessagePack/zlib protocol types live with that client,
not in the reusable Zahlen wire-protocol extension.

> **Rule: dependencies point outward from Core.** Plugins, extensions, and
> gameplay and the application host may consume Core; code under `src/`,
> `include/`, or `modules/` must never include, import, or link an outer-layer
> target. Core may not include the app-owned public headers
> `<App/{App,AppOutcome,HostRunner}.hpp>`.

`configure/check_core_layer_boundary.py` enforces the source/header half of this
rule during CMake configuration. `configure/check_core_purity.py` enforces the
inward half: no header under `include/Zahlen/Core/` includes a domain subsystem
or defines a type whose name carries a domain marker. It scans module imports and resolves headers
against the optional layers' and `app/include/`'s public include roots, so both
a spelled path and a short include such as `#include <App/App.hpp>` or
`#include <JSON/JSON.hpp>` are caught, with no application-facade exception.
Only `zahlen_application` and `zahlen_host_runner` publish `app/include/` to
their consumers; Core targets never receive that include root. Thus a Core
source including `<App/App.hpp>` also fails at compilation, independently of
the Python check. `HostRunner.hpp` and `App.hpp` consume `ZHLN::CLI` because the application
and host-runner targets link `zahlen_command_line`; Core does not link app/. CMake
links remain explicit: the composition roots in `app/`, samples, tests, and
host tools may select the targets they use, while Core targets must not depend
on them.

`configure/check_layer_dag.py` enforces the edge *between* the optional layers
that has to point one way: nothing under `plugins/` or `extensions/` may include
a `gameplay/` header or **link** a `gameplay/` target. `gameplay/` is written
against the reusable layers, so the reverse edge is circular in effect -- the
layer below cannot be built or run without the domain layer above it. The check
exists because that edge really was crossed: `Scripting.cpp` called
`RagdollAuthoring::BuildHumanoidBipedRagdoll` and its target linked
`zahlen_ragdoll_authoring` and `zahlen_datamodel`. Both are gone; the mechanism
that replaced them is below.

The `plugins/` ↔ `extensions/` edges are deliberately *not* restricted: UITOML is
a plugin that names `GUI::UINode` from `extensions/UI`, and the network
extensions build on the plugin serializers. Those are design decisions, not
accidents, and a rule against them would fail the existing composition.

### Inverting an edge: how gameplay reaches a generic layer

A generic layer must be able to invoke domain-provided policy without knowing the
domain exists, and a gameplay or plugin module must be able to contribute one
without inverting the DAG. `Zahlen/COM/IPlugin.hpp` (`IPlugin` and its optional
frame interfaces), `Zahlen/COM/ICapabilityHost.hpp`,
`Zahlen/COM/IServiceRegistry.hpp` (`IEngine::Services()`), and
`UI/FontLoader.hpp` (`BakedFontLoader`) are the canonical seams:

1. **Core declares the shape.** `IPlugin` declares the lifecycle hooks
   (`OnStart`, `OnStop`) and `IPluginTick` / `IPluginBeforeRender` /
   `IPluginAfterTick` declare the optional frame hooks, each taking an
   `ICapabilityHost*`. `IServiceRegistry` holds type-keyed COM services. Core
   names no gameplay, asset, or format domain.
2. **The layer or plugin provides the value.** Gameplay, asset, scene, and
   extension plugins implement `IPlugin`, whichever optional frame interfaces
   they need, and any secondary COM interfaces against Core's reflected ECS
   components and capability facades.
3. **The host connects them.** `app/Application.cpp` supplies the reusable
   `zahlen_application` preset and outer loop for ordinary C++ games;
   `app/exec/main.cpp` is a compiled `App().Run(...)` physics/lighting/audio sandbox.
   Host-specific choices live
   in dedicated executables: `utils/editor/main.cpp` owns the paused world
   editor, `utils/benchmark/main.cpp` owns a headless logic workload, and
   `utils/scene/main.cpp` owns document boot, fallback, Discord and the Lua
   graphics-file watcher. They install their modules before the first scene.
   Core exposes neutral Engine and module contracts and never names optional
   layers; the host-facing `<App/App.hpp>` belongs to `zahlen_application`
   and binds `EngineConfig` through reflection in the host layer. `EngineConfig` is the canonical engine, physics and renderer configuration;
   App's lifecycle callbacks live on `Application`, while the low-level
   `Engine::Run` accepts an explicit `EventPoller` for hosts that need one.

### Targets and dependency order

Each feature directory owns its sources and target. The directory hierarchy is
not a monolithic library boundary: consumers link the capability they need,
and optional third-party dependencies stay local to the owning target.

| Target | Directory | Role |
| :--- | :--- | :--- |
| `zahlen_meshlet` | `plugins/AssetCooking/` | Meshlet builder (`Meshlet.hpp`, `MeshletUpload.hpp`); owns vendored `meshoptimizer` |
| `zahlen_assets` / `zahlen_plugin_assets` | `plugins/Assets/` | Runtime prefab cache, spawner, environment sync, `ISceneResourceCache`, and `ITextureCache` registered on `IEngine::Services()` |
| `zahlen_scene` / `zahlen_plugin_scene` | `plugins/Scene/` | Scene document validation, instantiation, extraction, and `Scene::ISceneService` |
| `zahlen_serialization` | `plugins/JSON/` + `plugins/TOML/` | Reflection-driven JSON/TOML documents; JSON owns simdjson |
| `zahlen_lua` | `plugins/Lua/` | Sandboxed reflection-driven Lua state evaluation and transactional patching; owns LuaJIT |
| `zahlen_gltf_assets` / `zahlen_plugin_gltf` | `plugins/glTF/` | glTF/GLB importer; owns cgltf and links `zahlen_meshlet` and `zahlen_serialization` |
| `zahlen_bsp_assets` / `zahlen_plugin_bsp` | `plugins/BSP/` | Source BSP/StudioModel importer and `IAssetImporter` plugin |
| `zahlen_fonts` | `plugins/Fonts/` | Baked-font loader for fontbm pairs and cooked font containers |
| `zahlen_svg` | `plugins/SVG/` | Optional resvg-backed SVG rasterizer |
| `zahlen_asset_cooking` | `plugins/AssetCooking/` | Host-side image, radiance, mesh, animation, font, and pak codecs used by `zcook` |
| `zahlen_network` | `extensions/net/Network/` | `ZHLN.Wire` and replication over the engine ECS |
| `zahlen_http`, `zahlen_remote_asset`, `zahlen_github` | `extensions/net/{HTTP,RemoteAsset,GitHub}/` | Optional HTTP transfer, remote-asset cache, and GitHub tree adapter |
| `zahlen_cdn` | `extensions/net/CDN/` | Base-URL asset `Fetch` (cache, else download) and `Load` (cache, else raw bytes) over the remote-asset cache |
| `zahlen_animation`, `zahlen_camera`, `zahlen_character_controller`, `zahlen_terrain`, `zahlen_ui_schema`, `zahlen_vfx` | `extensions/` | Reusable animation, camera, controller, terrain, UI, and VFX capabilities |
| `zahlen_scripting`, `zahlen_console`, `zahlen_editor` | `extensions/` | Lua-independent reflection property inspector, developer console, and editor |
| `zahlen_project_light_lua` | `app/exec/ProjectLight/LuaBindings/` | DataModel ↔ LuaJIT adapter; the only target where the two layers meet |
| `zahlen_alife`, `zahlen_interaction`, `zahlen_fallback_scene` | `gameplay/` | Domain-specific simulation, interaction rules, and fallback game scene |
| `zahlen_datamodel`, `zahlen_project_light_client` | `app/exec/ProjectLight/` | ProjectLight's stable-ID object graph and optional native client |
| `zahlen_host_runner` | `app/` | Shared process/crash/task lifetime and frame pacing; `KernelApp` drives Kernel-only tools with no gameplay links; publishes `app/include/` |
| `zahlen_application` | `app/` | Game loop, reflected/registered CLI, layers and CMake-generated optional-module wiring; publishes `app/include/` and links the engine-independent `zahlen_command_line` for the `App.hpp` facade |
| `zahlen_project_light_app` | `app/exec/ProjectLight/ClientMain.cpp` | Optional ProjectLight entrypoint: App lifecycle with only the client's selected modules and connection preflight |
| `zahlen_scene_documents` | `utils/scene/` | TOML/Lua scene import shared only by tools |
| `zahlen_world_editor`, `zahlen_benchmark_app`, `zahlen_scene_host` | `utils/{editor,benchmark,scene}/` | Separate world-editor, headless-benchmark and scene/file-watcher hosts |

`ZHLN_BUILD_EXTRAS` remains the existing CMake option for compatibility; it now
gates the optional `plugins/`, `extensions/`, and `gameplay/` build layers.
`zahlen_extras` also remains as a downstream compatibility `INTERFACE` target,
but in-tree code links individual targets so it does not pull unrelated
subsystems into an executable. `plugins/AssetCooking/` is the deliberate
exception to the option: `cmake/AssetPipeline.cmake` configures the host-side
codec target for `zcook` even when optional runtime layers are disabled.

The root CMake configuration establishes target order: plugins provide the
serializer, extensions provide reusable systems and I/O, gameplay and
`app/exec/ProjectLight/` create their libraries, and the Lua binding target is
configured after the DataModel it binds exists. `zahlen_serialization` publishes `zahlen_ui_schema` because
`UI.hpp` names the UI schema in its public API. Other dependencies stay
private where they are implementation details.

The ProjectLight Lua bindings live inside `app/exec/ProjectLight/LuaBindings/`: the
adapter links both `zahlen_datamodel` and `zahlen_lua`, while `zahlen_lua` links
no ProjectLight target at all, letting any host or tool take declarative Lua
state evaluation without ProjectLight.

### What the boundary buys

The core-only configuration (`-DZHLN_BUILD_EXTRAS=OFF`) does not build the
optional format/runtime/gameplay libraries or require simdjson, resvg, libcurl,
or LuaJIT for those layers. The offline `zcook` tool and its asset-cooking
codecs remain available. More optional dependencies can be disabled at their
own target, such as `-DZHLN_BUILD_SVG=OFF` or `-DZHLN_BUILD_HTTP=OFF`; an
unavailable library skips only the target that needs it.

A few examples illustrate the intended seam:

* **Scenes are consumer documents and orchestration.** `plugins/Scene/Scene.hpp`
  owns the STL document and capability-only Instantiate/Extract. `zahlen_scene`
  uses IEntities/IAssetLibrary/IGraphicsDevice/ISimulation; hosts prepare prefab
  sources explicitly. Core keeps only POD component values in
  `include/Zahlen/Render/SceneValues.hpp`.
  TOML/Lua document adapters remain
  consumers; no Core source includes or invokes a Scene document.
* **Model import is a plugin.** `plugins/glTF/Assets.cpp` reads a model
  using cgltf, stb_image, and `plugins/JSON`, then registers cooked geometry/materials/rigs through `IAssetLibrary` and `IGraphicsDevice`. Core reads the cached structure
  and instantiates it; it never calls the importer or depends on glTF parsing.
* **Fonts follow the same pattern.** Hosts explicitly read a bake through
  `plugins/Fonts/` and upload it through capabilities into their host-owned
  context/atlas. Core supplies no production font-loader callback.
* **ProjectLight is application policy.** Its `DataModel` owns stable
  Instance IDs and the object graph; bindings and the native client adapt that
  graph to existing engine APIs without making Core depend on LuaJIT, sockets,
  or the ProjectLight protocol.
* **Lua is a state-only plugin, never a per-frame scripting runtime.** Core
  knows nothing about Lua, FFI, or Fennel; all frame simulation runs in C++26
  systems. `plugins/Lua/` (`Lua`) evaluates bounded, sandboxed Lua
  chunks (`no ffi/io/os/package/debug`) into C++26 reflected structs and
  components at startup, scene load, hot-reload, or console `patch`. The
  Lua-independent property inspector lives in `extensions/Scripting/`.

The ordinary-game composition root lives in `app/Application.cpp`, above
`src/`. `App` binds configuration CLI options, registers host-owned
`IAssetFileProvider` and `IAssetImporters` on `IEngine::Services()`,
resolves dynamic `IPlugin` manifests through
`PluginManifestRegistry`, and runs registered layers in order. Application code
contains no optional-module compiler definitions or `#if` wall. `app/exec/main.cpp`
links `zahlen_application` and contains only game code. Tool-specific
composition roots remain separate executables under `utils/`; `zahlen_ui_editor`
is a Kernel-only composition root under `app/exec/`. Core runs without optional
targets and names no optional plugin implementation.

---

## 1.3 Type Ownership and Include Discipline

There is no engine-wide type header, and there is no plan to grow one. A shared
type lives with the subsystem that owns its meaning, and a file reaches every
type it spells through its own includes.

> **Rule: a header declares what its subsystem owns; a source names what it
> uses.** Reaching a type through a neighbour's includes is the defect the rule
> prevents. It is invisible in review, it survives every test, and it turns one
> struct edit into a rebuild of the engine.

### Naming taxonomy: no more "Handle"

Four unrelated concepts used to be called `Handle` in this tree. They now have
four disjoint vocabularies, and `configure/check_handle_taxonomy.py` fails the
configure if a public type reintroduces the old word:

| Concept | What it is | Name it |
| :--- | :--- | :--- |
| inert key | an integer index, generation or hash with no methods that act on a resource | `*ID` — `TextureID`, `BufferID`, `PipelineID`, `VoiceID`, `BodyID`, `RagdollID` |
| domain facade | a non-owning object you call methods on to command a subsystem | a noun — `GraphicsDevice`, `Simulation`, `DebugDraw`, `AssetLibrary`, `AudioEngine` |
| scoped permission | a begin/end token that cleans up on exit | `*Scope` / `*Target` — `FrameScope`, `SessionScope`, `FrameTarget` |
| owning allocation | creates and destroys a heavy object | `std::unique_ptr<T>` or `*Instance` |

A borrow that is neither an owner nor an ID is a `*View` (`EngineView` in the
headless test fixture): it is a trivially copyable value constructed from a live
`Engine&`, with no `reset()`, no `get()` and no ownership semantics. The
remaining "handle" spellings in the tree are OS/API words (`CloseHandle`,
`VK_NULL_HANDLE`, `NativeHandle()`), event `*Handler` types and verbs such as
`HandleDeviceLost` — different meanings, not the four confused ones.

| Type | Home | Who names it |
| :--- | :--- | :--- |
| `EnumFlag`, `EnableEnumFlags<Enum>` | `Zahlen/Core/EnumFlags.hpp` | any header with a flags enum |
| `ResourceID` | `Zahlen/Core/ResourceID.hpp` | self-initializing opaque ID wrapper (`IsValid()`, `explicit operator bool()`, `<=>`, `std::hash`) |
| `AudioClipID`, `HashAudioClipID` | `Zahlen/Audio/Types.hpp` | audio clip cache keys (`CacheClip`, `AudioSourceComponent`, `AudioEvent`) |
| `MaterialID`, `HashMaterialID` | `Zahlen/Render/IDs.hpp` | material-facing headers and the components that hold a reference |
| `Physics::CollisionShapeID` | `Zahlen/Physics/IDs.hpp` | physics- and prefab-facing headers that reference a runtime triangle-mesh collision shape |
| `ScissorRect`, `ViewportRect` (with `Extent2D`, `Offset2D`) | `Zahlen/Math/Geometry2D.hpp` | GUI, windowing and renderer alike |
| `VertexPosition`, `VertexTangentFrame`, `VertexSurface`, `VertexSkin`, `PackedRGBA8`, `Packed1010102`, `PackedHalf2` | `Zahlen/Render/Vertex.hpp` | the cooker and both consumers of a vertex |
| `VoiceID`, `AudioBus`, `AudioBusID`, `AudioAttenuationModel`, `AudioPlaybackMode`, `AudioReverbPreset`, `Audio::Attenuation`, `Audio::Occlusion`, `AudioReverbConfig`, `AudioFilterType`, `AudioWaveformType`, `AudioNoiseType` | `Zahlen/Audio/Types.hpp` | audio and its callers; no renderer is involved |
| `UIBatch`, `UIDrawData` | `Zahlen/GUI/Data.hpp` | GUI produces it, the renderer's `RenderUI` consumes it |
| `TextureID`, `RenderTextureID`, `BufferID`, `PipelineID`, `MeshID`, `ResourceGroupID`, `SystemTextures`, `FrameTarget` | `Zahlen/Render/IDs.hpp` | the renderer and the components that hold a GPU resource — deliberately free of Jolt |
| `DrawFlags`, `TextureFormat`, `MipMode`, `TexturePixelElement`, `CSGOperation`, `CSGModifier` | `Zahlen/Render/Types.hpp` | the renderer (`Mesh`, `MeshletStreams`, `Material`, and `MaterialBuildDesc` stay private in `src/Render/Mesh.hpp` and `src/Render/Material.hpp`) |
| `Render::Meshlet`, `MeshletBuildResult`, the `kMeshlet*` limits | `Zahlen/Render/Meshlet.hpp` | the meshlet cooker and the renderer |

Two consequences are the point of the split. Editing a renderer struct
recompiles the renderer and its consumers instead of every translation unit that
wanted an `EnumFlag`; and a subsystem that names no Jolt type never compiles
`<Jolt/Jolt.h>` — `zahlen_window` carries neither Jolt's headers nor its `JPH_*`
ABI macros, because `<Zahlen/Window/Window.hpp>` reaches none of its types.

`configure/check_include_provenance.pl` runs at CMake configure time and fails the
build when a file spells a tracked first-party type, or any `JPH::` type, that no
include in its own closure provides — and when an include names a first-party
header that does not resolve. It is Perl rather than Python because the check
re-reads the whole tree at every configure: it caches per-file scan results in
the system temp directory keyed by path, mtime and size, so a rerun on an
unchanged tree revalidates instead of rescanning, and a changed or missing file
is always recomputed from scratch. As with the boundary rule above, this is
enforced rather than documented.

The generated GPU types are not part of this closure at all. `GeneratedGpuTypes.hpp`
(shader tool output) is named in exactly one header, `src/Render/GPULayout.hpp`,
which is renderer implementation: nothing under `include/` includes it, names a
`Slang::` type, or needs the shader tool to have run.

The structs the engine and the shaders share are *generated*, from the same
reflection that decides their layout: `utils/zshader` emits every GPU-visible
struct -- `Particle`, `ParticleEmitterParams`, `MeshParticleEmitterParams`,
`Light`, `FrameUniforms` and the renderer-only ones -- with the members at the
offsets Slang seated them, the `_padN` between them and the `alignas` each lane
carries, and asserts each struct against the reflection it came from. There is no
hand-written half of the ABI to keep in sync, and no second spelling per concept.
The engine authors its own terms (`Zahlen/Render/ParticleEmitter.hpp`,
`Zahlen/Render/FrameData.hpp`) and the renderer packs them at the submit boundary
(`src/Render/GPUPack.cpp`): a member the shader no longer declares breaks the
build in that pack function, where the shader's layout is the only thing being
spoken -- never in a public type.

---

## 1.4 Header Layout Mirrors the Target Layout

`include/Zahlen/` contains stripped public COM, value-type, ECS, and render
utility headers grouped by subsystem. Optional runtime services and format
plugins live in `plugins/` and `extensions/`:

| Header directory | CMake library / package | Role |
| :--- | :--- | :--- |
| `include/Zahlen/Core/` | `zahlen_engine` (`Zahlen::Engine`) | Core value types, COM ABI primitives, reflection utilities |
| `include/Zahlen/COM/` | `zahlen_engine` (`Zahlen::Engine`) | Public COM capability interfaces, fixed-layout descriptors, and the exported `CreateEngine` / `CreateLogicWorld` / `CreateLogger` / `CreatePlugin` factories |
| `include/Zahlen/Math/` | `zahlen_engine` (`Zahlen::Engine`) | Header-only math types |
| `include/Zahlen/Threading/` | `zahlen_engine` (`Zahlen::Engine`) | Task scheduler contracts |
| `include/Zahlen/ECS/` | `zahlen_engine` (`Zahlen::Engine`) | `Entity.hpp` identity handle; component structs live by domain |
| `include/Zahlen/Physics/` | `zahlen_engine` (`Zahlen::Engine`) | Physics shapes, values, and components |
| `include/Zahlen/Render/` | `zahlen_engine` (`Zahlen::Engine`) | Render values, scene vocabulary, skeletal metadata, and components |
| `include/Zahlen/Audio/` | `zahlen_engine` (`Zahlen::Engine`) | Audio event/voice descriptors and components |
| `include/Zahlen/Input/` | `zahlen_engine` (`Zahlen::Engine`) | Header-only input key/axis constants and types |
| `include/Zahlen/GUI/` | `zahlen_engine` (`Zahlen::Engine`) | Header-only POD submission/font structs (`Data.hpp`, `Font.hpp`); Clay & `HostUI` live in `extensions/UI/` (`zahlen_ui`) |
| `include/Zahlen/Engine/` | `zahlen_engine` (`Zahlen::Engine`) | `Clock.hpp`, `Components.hpp`, `ComponentWalk.hpp`, and `SceneResources.hpp` (component retirement policies) |
| `extensions/FileSystem/` | `zahlen_filesystem` (`Zahlen::FileSystem`) | Static host VFS and `.pak` archive library (never linked by `libzahlen_engine.so`) |
| `plugins/AssetCooking/` | `zahlen_meshlet` (`Zahlen::Meshlet`), `zahlen_asset_cooking` (`Zahlen::AssetCooking`) | Meshlet builder (`Meshlet.hpp`, `MeshletUpload.hpp`) and offline codecs |
| `plugins/Assets/` | `zahlen_assets` / `zahlen_plugin_assets` (`Zahlen::Assets`) | Runtime prefab cache, spawner, environment sync, `ISceneResourceCache`, and `ITextureCache` |
| `plugins/Scene/` | `zahlen_scene` / `zahlen_plugin_scene` (`Zahlen::Scene`) | Scene documents, validation, instantiation, extraction, and `Scene::ISceneService` |

Engine implementation headers (`Engine.hpp`, `FramePlan.hpp`, `World.hpp`,
`SystemWiring.hpp`, window backends) live privately under `src/`.

**Public consumer utilities.** Stateless helpers are installed with the public
headers that own their domain: `ZHLN::GeometryPrimitives` generates CPU mesh
data, `ZHLN::MeshUpload` uploads caller-provided streams, and the ECS query and
system-registration helpers live under `Zahlen/ECS/`. Scene construction is
explicit: acquire mesh/material references from `ISceneResourceCache` and bind
them to the entity with `BindEntity`, or upload geometry directly and release
it safely via `DestroyBuffer` / `UnloadTexture` / `UnregisterMaterial`.

Components follow the same rule as the code that runs on them. `zahlen_ecs`
stores components; it does not define them, because a mesh component that names
`Render::Types` would make the ECS layer depend on the renderer. Each domain
defines its own:

| Component header | Owner | What it holds |
| :--- | :--- | :--- |
| `Physics/Components.hpp` | `zahlen_physics` | Bodies, sensors, ragdoll state and the ragdoll command queue |
| `Render/Components.hpp` | `zahlen_render` | Meshes, materials, lights, cameras, particles, decals, volumetrics |
| `Audio/Components.hpp` | `zahlen_audio` | Audio sources and listeners |
| `Engine/Components.hpp` | `zahlen_engine` | Aggregates the three above and adds the components that belong to no single subsystem: transform, naming, hierarchy, tags, motor state |

`Engine/Components.hpp` is the one include a system or suite needs when it spans
domains; the `ZHLN::Components::` names are unchanged. A component's COM identity is its canonical type
name, so it carries the declaring struct: `CameraComponent` is published as
`ZHLN::RenderComponents::CameraComponent`, not `ZHLN::Components::CameraComponent`.
Look components up through the typed `IEntities::UniqueEntity<T>()`/`Get<T>()`
overloads, which derive that name from the type, rather than comparing strings. Light-bake vocabulary
(`ShapeKind`, the bake-ownership bits) sits in `Render/SceneValues.hpp` so a
cooking tool can include the values without the components.

### Logging: two tiers, one seam

Layer 0 (`include/Zahlen/Log.hpp`) knows no subsystem: a severity, a source
(file, function, line and an optional open *channel* name), a sink value, and
`Panic`/`Assert`. There is no enum of components in it. A subsystem names
itself where it lives -- `inline constexpr ZHLN::LogChannel kVkLog {"Vulkan"};`
in `src/Vulkan/` -- and a call site reads `kVkLog.Warn(...)` or
`ZHLN::Log<LogSeverity::Warning>(kVkLog, ...)`. A new plugin adds a channel
without touching Core, and a sink matches on the channel name structurally
(`source.channel == "DeviceLost"`) instead of parsing message text.

`FormatLogLine` is header-inline and ABI-free: the console, a file sink, a test
capture ring and a harness counter all render a line identically without
agreeing on a `std::string` across a DSO.

Message style follows from the same idea. A line reads `<subject> <action>
(<key>=<value> ...)` -- `MeshShader fallback (vertices=32, budget=64)`,
`Windowed session failed (stage=os-window-create)`, `Global texture slots
exhausted (slots=4096, upload=refused)`. Lowercase after the subject, no trailing
full stop, and no `[Vulkan]`-style tag pasted into the text: the channel already
prefixes the rendered line, so a tag in the message would print twice. A leaf
that returns an error does not also log it; the boundary that turns the code into
a frame result is where it gets said.

#### Free functions: report, inject, or batch

The same rule binds a free function harder, because it has no `this` to hang a
decision on. A free function that reaches for the ambient sink (`ZHLN::Log(...)`,
`kSomeLog.Warn(...)`, `GetLogSink()`) is not a function of its arguments: it
cannot be tested without a live logger, a caller cannot ask it to stay quiet, and
two threads calling it contend on one sink. Three shapes keep it referentially
transparent, in order of preference.

1. **Return the failure.** A leaf that can fail returns `std::expected<T, E>` --
   `E` being the component's own enum -- or `COM::Result<T>`, and says nothing. The boundary that turns the
   code into a frame result -- the ECS system, the module step, the COM method --
   is the one that logs, and it is the only one that knows what the failure means
   for a frame. `[[nodiscard]] auto ComputeMeshNormals(std::span<const FVec3>,
   std::span<FVec3>) noexcept -> std::expected<void, CookError>` beats a `void`
   that prints.
2. **Return the batch.** When several items can each fail without stopping the
   pass, the function returns `BatchResult<T, E>` (`include/Zahlen/Core/
   BatchResult.hpp`): successes on one side, per-item errors on the other. The
   caller's `ForEachError` is the only place that decides what a line looks like,
   so the leaf never needs a level, a channel, or a throttle. Use it rather than a
   log per item; a batch of thirty misses is thirty lines nobody asked for. It is
   not a licence to collect: three symbol names behind one decision are one error,
   and the first name that failed is the whole of the news. Reach for a batch when
   the caller will enumerate the misses, not when a `std::vector` was easier than
   a `bool`.
3. **Take the sink.** When tracing is intrinsic to the work -- progress over a
   long bake, a per-item debug diagnostic -- the function takes a borrowed
   `const ILogger* log = nullptr`. `ILogger::Warn(log, ...)` checks the pointer
   and severity before formatting. Tests can pass a capture logger. Pass a
   `WireLogChannel` when the work needs a channel.

The state half of the same rule: a free function must not keep anything between
calls. No `static bool warned = false;` throttle, no `static int state` latch, no
`thread_local std::vector` scratch. Rate-limit state is state -- `struct
SolverState { bool largeDtWarned = false; }`, an ECS component, or a field on the
subsystem that owns the lifetime -- and it is passed in, so a test can set it, a
debugger can show it, and two threads do not share it. A node's scratch belongs
in `ECS::Local<T>`; a process-wide backend's belongs to the object that opened
it. `static` inside a function is invisible in a profile and survives every test
that meant to reset it.

One exception, and only one: a third-party C hook with no userdata slot -- Jolt's
`JPH::AssertFailed`, a POSIX signal handler -- has nowhere to put its state but
the translation unit. There it is a single `std::atomic` with a comment saying
which ABI forced it, not a struct named after a subsystem it does not have.

`include/Zahlen/COM/` shares `LogSeverity` with Layer 0 via `Zahlen/Core/LogLevel.hpp`
(`<cstdint>` only) and declares its own wire copies (`WireLogSource` over
`COM::StringView`, `WireLogContext`) without including `Zahlen/Log.hpp`, so a
strict COM consumer logs through `ZHLN::ILogger::Info(logger, "...", args...)` without
acquiring the ambient sink. All domain interfaces and value types under
`include/Zahlen/COM/` live in flat `namespace ZHLN` (keeping `#include <Zahlen/COM/*.hpp>`
paths as the visual ABI fence); `namespace ZHLN::COM` is reserved strictly for
the transport/ABI protocol (`include/Zahlen/Core/COM/`) and the exported raw
DSO entrypoints (`ZHLN::COM::CreateEngine`, `CreateLogicWorld`, `CreateLogger`,
`CreatePlugin`, `RenderGraphDump`). The two worlds meet in
exactly one place, `src/Engine/COM/`: `LogBridge.hpp` publishes an `ILogger` as a
Layer-0 `LogSink`, `RawSinkLogger.hpp` does the reverse for a host sink chained
into a minted hub, and `configure/check_com_boundary.py` keeps it that way.

Only pervasive definitions stay at the root of `include/Zahlen/`: `Common.h`
(the `ZHLN_API` ABI macros), `Config.hpp`, `Error.hpp`, `Log.hpp`, and
`Format.hpp` (whose formatter specializations span Entity, Jolt, and the
renderer, so it cannot live under any one of them without inverting an edge).

There are no forwarding headers. The relocation was staged with one-line shims
at the old root spellings and completed by re-pointing every consumer and
deleting them, so a header is reachable at exactly one path — the one its
subsystem owns. Three directories were also re-cased in place (`ecs/` → `ECS/`,
`gui/` → `GUI/`, `physics/` → `Physics/`); that rename never had shims, because
a shim beside a case-only-renamed directory collides with its real header on a
case-insensitive filesystem.

An application links `app/` and may therefore use `<App/Zahlen.hpp>`
(`app/include/App/Zahlen.hpp`), which pulls the engine surface an
application actually compiles against together with the host headers
(`App.hpp`, `HostRunner.hpp`, `Outcome.hpp`). This umbrella belongs to the application layer and is not visible to Core
targets; the engine has no engine-wide header.

---

## 2. Mathematical & Geometric Conventions

Zahlen adheres strictly to standard Vulkan and Jolt Physics conventions across both CPU host code and GPU shaders:

### Coordinate System (World Space)
* **Handedness**: **Right-Handed**
* **Axes**: 
  * **$+X$**: Right
  * **$+Y$**: Up
  * **$-Z$**: Forward
* **Camera Orientation**: Default forward vector looks down **$-Z$** (at `yaw = -90.0f` and `pitch = 0.0f`).

### Matrix Layout & Multiplication Order
* **Storage Layout**: **Column-Major** in both C++ (`ZHLN::Mat4x4`) and Slang (compiled with `-matrix-layout-column-major`).
* **Multiplication Order**: **Column Vectors** ($M \cdot v$). Shaders and host code execute `mul(matrix, vector)` / `m * v`.

### Winding Order & Culling
* **Front-Face Winding**: **Counter-Clockwise (CCW)** (`VK_FRONT_FACE_COUNTER_CLOCKWISE`).
* **Cull Mode**: **Back-Face Culling** (`VK_CULL_MODE_BACK_BIT`).

### Extents & Bounding Volumes
* **Box Convention**: **Half-Extents** ($\frac{\text{Width}}{2}, \frac{\text{Height}}{2}, \frac{\text{Depth}}{2}$).
* **Usage**: `CreateBox(ctx, halfExtents)`, Jolt's `JPH::BoxShape`, and culling bounds all expect half-extents. Passing `(1.0, 1.0, 1.0)` creates a box of dimensions $2 \times 2 \times 2$.

### Projection & Clip Space
* **Depth Range**: **$[0, 1]$** (Vulkan Zero-to-One depth range).
* **Y-Axis Clip Space**: **Y-Down** in clip space, handled natively inside `Math::CreatePerspective` and `Math::CreateOrtho` via a flipped Y-column.

---

## 3. Frame Lifecycle & Execution Order

Each frame executes a **frame plan**: an ordered list of steps that core seeds
with its own and that modules contribute to by declaration. `Engine::Tick`
executes the plan and nothing else -- the engine holds no callbacks to replay and
no ordering of its own beyond the steps `BuildCoreFramePlan` places.

A module says what it wants to run and where, and never touches the schedule:

```cpp
// extensions/CharacterController/CharacterController.cpp
constexpr ModuleStep kFrameSteps[] = {
    {.phase = FramePhase::Input,        .name = "CharacterInput",       .run = &CharacterInputStep,
     .placement = StepPlacement::Before, .anchor = "HostUICallback"},
    {.phase = FramePhase::PlayerIntent, .name = "PlayerInputTranslate", .run = &PlayerIntentStep,
     .placement = StepPlacement::After,  .anchor = "MainECBPlayback"},
};
```

Internal core `SystemWiring` registers steps, and `FramePlan::Compose` places
them against anchor names all or nothing, reporting
`FramePlanError::AnchorMissing` when an anchor is absent. External hosts and
plugins attach lifecycle callbacks as `IPlugin` layers via
`App::AddPlugin` or `App::LoadPlugin`.

Two consequences are worth stating, because they are what the design buys:

* **The plan is composable, and its vocabulary is public.** Anchor names are the
  contract between a module and core. A rename in `BuildCoreFramePlan` is a
  breaking change, and it is reported rather than absorbed.
* **Neither the plan nor the compiled system graphs are rebuilt with the scene.**
  `Engine::Create` compiles core's system graphs (and marks them dirty when a
  module installs graph systems); `ClearScene` keeps both the frame plan and the
  compiled system graphs intact and resets each node's `Local<T>` state in place.

An ordinary game's C++ source is compiled into its executable. `Application`
runs its callback **before** the engine's frame plan. System-driven games may
omit the callback and install their own ECS systems instead:

```
App: IEngine::ProcessEvents → clear host UI → layers.Tick → layers.UI / SubmitUI
     → Run(IEngine&, dt) → IEngine::Tick(dt)
Tick: state-file watches → PlayerIntent → Physics
      → ECS systems (including interpolation / audio) → Camera → Render / Present
Exit: layers.Stop (reverse registration order) → Engine destroyed
```

1. **Input & OS Events**: `Application` calls `Engine::ProcessEvents` before layers/gameplay. `Kernel::ProcessEvents` detects a changed primary framebuffer extent and notifies the renderer; Engine consumes the WindowInputReceiver's `KernelSession::ConsumePendingResize` notification during the same pump (including headless/TTY synthetic sizes). Neither `Application::RunConfigured` nor the low-level `Engine::Run` skips a gameplay frame for resize.
2. **Compiled gameplay**: `App().Run(callback)` owns the per-frame game update. `App().Install(...)` performs host capability setup after factory initialization. Native Module installation is not a COM host operation. `App().AddLayer(...)` owns heterogeneously typed Start/Tick/UI/Stop layers (including UI-only, Stop-only and move-only ones) using a one-time state allocation and four plain function pointers, no virtual call per frame. A layer's `Start` may return `std::expected<void, std::string>`. An error ends the run as `AppError::SceneInitFailed` with the message as its detail, and `main` maps that failure to a failed process exit. `UIEditor` uses this to report a headless engine, which lends no `IWindowHost`. Start runs after the scene, Tick runs before the optional `Run(callback)`, and UI runs explicitly in the host before `IEngine::Tick`. These phases follow registration order. Stop runs once in reverse registration order while Engine resources still exist, whether the loop closes normally or a frame fails. CLI early exits and failed initialization do not start/stop layers. `Engine::Run` remains a low-level Core entry for bespoke hosts with their own composition and event poller.
   `Application::Run(std::span<char* const> args, callback)` reflects its `EngineConfig` and combines it with optional `.WithConfig(gameLaunch)` and `.CLI().Add(...)` / `.CLI().Extend(...)` bindings; the `Run(argc, argv, callback)` adapter checks C arguments first. `ZHLN::CLI::Parser` (in `extensions/CommandLine`, target `zahlen_command_line`) owns tokenization, help/version printing, `ZHLN::CLI::LoadEnv`, and reflection-based struct binding (including `std::optional`, repeatable `std::vector`, and nested aggregates with prefixed keys such as `physics.maxBodies` -> `--physics-max-bodies`), keeping generated flag keys, aliases, and enum choices across copies while borrowing bound targets through the synchronous parse. Duplicate engine/game/custom keys are rejected, never shadowed or mirrored. Non-`App` tools can link `zahlen_command_line` directly without pulling in `App` or `EngineConfig`. Host-owned `ParseEngineConfig` (declared in `<App/HostRunner.hpp>`) adapts `EngineConfig`, graph/debugger commands, and environment defaults (`ZHLN_VALIDATION`, `ZHLN_HEADLESS`) without adding process state to `EngineConfig`.
   The COM factory internally publishes a **copy of the effective EngineConfig** for native engine systems; Application has no service-container access. Systems may resolve `ECS::Res<EngineConfig>` from `ExtensionServices`. This service exists on CLI and no-CLI runs; neither argv nor CLI handlers enter Engine services. There is no KernelApp implementation in the current tree; older references to that runner are historical.
   `Application::Run` return `AppRunResult = std::expected<AppExitReason, AppError>` rather than an OS exit integer. CLI help/version/graph requests and normal host closure are distinct `AppExitReason` values; a rejected command line arrives as `AppError::InvalidArguments` (the parser itself already printed the reason only it knows) and a scene/tick failure as `AppError::PreparationFailed` / `AppError::FrameTickFailed`. `AppError` names no engine-internal code, because none is in the SDK. `app/exec/main.cpp` and `app/exec/UIEditor.cpp` map success/failure to process status **only inside main**; tests inspect typed outcomes. This does not make process-wide `ProcessScope` state safe for uncoordinated concurrent runners.
3. **Physics Simulation Step**: The frame-plan physics step runs fixed 60 Hz (`1/60s`) substeps. Each substep invokes the character pre-hook, runs typed `PhysicsSystem::CommitImpulses` and plays its private command buffer, steps Jolt, then invokes the character post-hook. Impulse removals are visible to the next substep without flushing the main frame command buffer. Character grounded state and velocity are written to `CharacterMotorStateComponent`; gameplay policy reads that authoritative state directly.
4. **ECS System Graph**: `SystemGraph::Execute()` runs parallel engine systems (Animation, Articulation, Transforms, Audio — plus, when the matching modules are installed, Interaction and Terrain nodes contributed through the `Module` the application installed; `BuildSystemGraphs` walks `Engine::GetInstalledModules()` and asks each one for its systems). `VisualInterpolationSystem` reads PhysicsWorld pose history and writes interpolated transforms for dynamic and character body entities; static and kinematic bodies are skipped by component type.
5. **Render Graph Execution**: `CullingSystem` performs frustum culling, `LightingSystem` gathers lights, and `RenderSystem` records Vulkan commands and presents. `IEngine::Tick` returns `COM::Result<void>`, whose failure carries the real device-lost recovery failure; `FramePlan::Execute` stops at the first step that returns an error.

### 3.1 Signature-driven ECS systems

There are two tiers. Core engine systems are compiled into `SystemGraph`
(`src/ECS/`, private to `libzahlen_engine.so`); hosts, extensions and plugins
register against the stable COM scheduler (`ISystemScheduler`) through the
header-only adapters in `include/Zahlen/ECS/`. Both derive their component
accesses from the callable signature; only the vocabulary differs. See
`todo/ecs_signature_migration.md` for the consumer-side migration status.

#### 3.1.1 Internal graph (`src/`)

Register a free function, static member, or stateless callable with one line:

```cpp
void MoveUp(ECS::Query<Components::TransformComponent&> transforms, FrameDt dt) {
    transforms.ForEach([&](Entity, Components::TransformComponent& transform) {
        transform.position += ZHLN::FVec3{0.0f, dt.value, 0.0f};
    });
}

updateGraph.AddSystem<&MoveUp>();
// updateGraph.AddSystemBefore<&MoveUp>("TransformSystem"); // ordered insertion
```

`SystemGraph` reflects the callable's name and parameter types, resolves each
parameter from `SystemContext`, builds a direct invocation thunk, and infers
component dependencies from the query: `const T`/`const T&` reads, `T`/`T&`
writes. `Query::ForEach` iterates the intersection; `Get`, `Entities`, `Raw`,
`Patch`, and `Unique` support optional lookups/independent passes but
only for declared families. Queries can be projected to a read-only subset.
Declare `Registry&` explicitly when making structural ECS changes or calling
an existing callback that may do so; it conservatively conflicts with all
component accesses. `Res<T>` and `ResMut<T>` inject required services,
`Optional<T&>` / `Optional<const T&>` injects a nullable service, and the engine-owned
`FrameDt`, `FrameAlpha` and `FrameIndex` (declared in `Engine/Frame.hpp`, carried by
`Frame`) avoid guessing between otherwise identical scalar types. The
legacy `AddSystem(SystemInfo)` API remains available to external callers.
`Reflect::CallableInspector` in `Core/Reflection/Callable.hpp` provides
reusable P2996/P3096 callable names, parameter types, and invocation without
an ECS dependency. `ECS::SystemSignature` in `ecs/SystemSignature.hpp` applies
ECS-specific query/registry access rules to those parameter types. Bloomberg
Clang needs `-freflection` plus P3096's `-fparameter-reflection` (or the
unified `-freflection-latest`) for this API; `zahlen_enable_reflection()` probes
and applies the supported flag.

#### 3.1.2 Public COM scheduler (`include/Zahlen/ECS/`)

A consumer compiles `AddSystem<&Fn>` in its own translation unit. It reflects
`Fn`, turns each `Query<Ts...>` parameter into `System::ComponentAccess` entries
(plus event accesses), and registers one chained `System::Spec` with the
engine's scheduler. Supported parameter types are `Query<...>` (`T&` writable,
`const T&` read, `T*` / `const T*` optional, `Without<T>` exclusion),
`Commands`, `EventReader<E>` / `EventWriter<E>`, `ActionReader`, `AudioPost`,
`Simulation` (borrowed physics capability), `Res<T>` / `Optional<Res<T>>`
(COM service registry), `Local<T>` (per-node
scratch reset on `ClearScene`), `FrameDt` / `FrameAlpha` / `FrameIndex`, and
`ILogger*` / `const ILogger*` (borrowed, nullable logger). Structural changes go through `Commands`, never through a mutable
registry reference.

```cpp
// extensions/CharacterController/CharacterController.cpp
void DriveCharacters(CharacterQuery characters, MainCameraQuery mainCamera,
                     ActionReader actions, FrameDt dt) { /* typed slices only */ }

auto Layer::Start(IEngine& engine) -> COM::Result<void> {
    auto registered = AddSystem<&DriveCharacters>(*engine.Scheduler(), System::Stage::PrePhysics);
    if (!registered.has_value()) return COM::Error::SubsystemFailure;
    _movementToken = registered.value();
    return COM::Success;
}
```

`AddSystem` returns a `uint64_t` token that the caller unregisters via
`ISystemScheduler::UnregisterSystem(token)` in `Stop` / `OnStop` before a
plugin DSO is unmapped. Any `Local<T>` state is freed automatically by the
scheduler through `System::Spec::destroy` on unregister or teardown.
`App::AddSystem<&Fn>` is the equivalent for a host with no layer. Stages are
`PrePhysics`, `FixedStep` (run once per 60 Hz physics substep), `Update` and
`Render`; `Placement::Before` / `After` anchor against the core names in
`ISystemScheduler.hpp` (for example `"CameraSystem"`).

`AddSystem` is for genuine per-entity data transforms. A scheduled system must
only touch what its signature declares: the scheduler builds hazard edges from
component accesses, event accesses and `usesCommandBuffer`, and has no
visibility into an arbitrary capability call. In particular, a scheduled system
must not declare `Res<IEntities>` and then mutate arbitrary entities behind
the scheduler's back; structural/dynamic work belongs in `Commands`, in a
declared event channel drained by the host, or in an `IPlugin` phase outside
the parallel graph. `Res<T>` is for a subsystem-owned COM service that the
owning layer publishes deliberately — gameplay layers do not register core
engine interfaces (`IEntities`, `ISimulation`, `IAudioDevice`) into
`IServiceRegistry` merely to satisfy a signature. Stateful host services (GPU
resource owners, session/replication state machines, internally parallel
subsystem contexts) remain `IPlugin`s by design (§1.1).

Migrated systems (`FreeCam`, `CharacterController`, `CameraRig`, Interaction
door/button movement, `Net::InterpolateReplicated`) keep `Attach` / `Detach` /
`Seed` helpers over `IEntities` for cold-start and scene-load work.
`Query::From(IEntities&)` is the replay/test adapter for a system that is not
running under a scheduler.

### 3.2 Graphics Settings Flow

Graphics configuration flows in **one direction** through a single canonical model
(`include/Zahlen/Render/GraphicsSettings.hpp`):

```
UI (ImGui) / Lua scripts / quality presets / the settings menu
        │ IGraphicsDevice::ApplySettings(ZHLN::Render::...) / SettingEntry span
        ▼
GraphicsSettings (renderer-internal model: quality tier, post/GI, AA, shadows, RT config, environment)
        │ RenderContext::ApplySettings() — delta-detected
        ▼
RenderContext state (SetFrameData packs the engine's FrameData into the shader's
  own FrameUniforms; scene-pass push block, pipeline-variant selection, reactive
  GPU target resizes)
```

* **One owner**: the graphics device holds the settings. There is no ECS
  editing surface and no per-frame collector: a caller reads the value it owns,
  edits it, and hands it back. The renderer is a pure sink — it stores what it
  is given and never asks where the numbers came from.
* **Reactive deltas**: `ApplySettings` compares against the current state and
  reacts — e.g. a `shadowResolution` change (from ImGui, a script or a preset)
  resizes the cascade targets automatically. `SetGISettings` / `SetAAState` /
  `SetShadowResolution` remain only as legacy bridges for tools/tests.
* **Quality tiers**: `Low / Medium / High / Ultra / Custom` presets pin a
  signature of quality-relevant fields. They are application policy, not engine
  behaviour, so they live in `app/include/App/QualityPresets.hpp` as sparse
  `Render::SettingGroup` type aliases (`Render::Presets::{Low, Medium, High, Ultra}`),
  a runtime `QualityTier` wrapper, `SignatureOf`, and `DetectPreset`.
  `RayTracingConfig` is the extension point for the planned RT shadow-mask
  pass, À-Trous denoiser and VNDF glossy reflections (SPP, denoiser
  iterations, roughness cutoff, bounce budget).
* **GPU ABI safety**: every generated GPU type (the buffers and uniform blocks
  the renderer uploads, generated from the compiled `gpu_abi.slang` by
  `utils/zshader`) stays inside `src/Render/`; the types the engine also touches are
  its own domain structs (`Particles::Emitter`, `Render::Light`, `FrameData`), which
  the renderer packs into the generated ones at the submit boundary. Each
  generated type is checked against that same module at compile time
  (`src/Render/GPUABI.hpp`, a renderer header beside the types
  it checks). Push blocks are the renderer's, not the engine's -- they live in
  `src/Render/Internal.hpp`, and each is held
  against the shader modules that read it at the point of use --
  `ExecuteHeap<Shaders::Modules::BlitPS>(...)`, `DispatchHeap<...>`,
  `DrawIndirect<...>` all name their module(s) and assert
  `Vk::PushConstantLayoutMatchesAll` inside -- so a struct that drifts from its
  `.slang` declaration cannot build, and no new pass can skip the check by
  forgetting to register it.

---

### 3.3 Borrowed state and scoped access

Return shapes follow the semantics of what is looked up, not a blanket rule
about one type. `ZHLN::Optional<T&>` is `std::optional<T&>` where the standard
library provides it (C++26) and a pointer-backed reference wrapper with the
same monadic interface on older toolchains. It states a non-owning, possibly
absent borrow: no pointer arithmetic, `.transform()` / `.and_then()`, and no
ownership ambiguity.

| category | rule | examples |
| :--- | :--- | :--- |
| synchronized / locked data structure | **never return a borrow**, neither `T*` nor `Optional<T&>`; a scoped `With(key, fn)` holds the lock or reader lease for the whole call | `AssetCache::With(id, fn)`, `SkipList::With(key, fn)`, `AssetLibrary::WithCachedPrefab(hash, fn)` |
| single-object lookup / non-owning borrow | `ZHLN::Optional<T&>`, `std::nullopt` = absent | `HashMap::Find`, `UITree::FindNodeById`, `Registry::Get<T>`, `Engine::GetWindow` |
| buffers & contiguous sequences | `std::span<const T>` / `std::span<T>`, not a `T*` to the first element | `FrameDestinations::Windows`, `InputContext::ActionMaps`, `EnvironmentImageView` |

A `With(...)` visitor returning void gets `bool` (was the key found?). One that
returns a value gets `std::optional<Ret>` with `Ret` decayed, so a snapshot can
leave the lock without an out-variable and no reference can escape through the
return type. `AssetLibrary::WithCachedPrefab` takes void visitors only, because
its type-erased trampoline cannot carry a value back. `SkipList` also offers
`CopyValue(key)` for small scalars.

Runtime prefab, font, and texture caches live outside the engine core inside
`plugins/Assets/` (`zahlen_assets` / `zahlen_plugin_assets`), exposed across the
COM boundary via `IAssetLibrary`, `ISceneResourceCache`, and
`ITextureCache` registered on `IEngine::Services()`. Lookups crossing COM
return fixed-layout values (`Result<T>`) or refcounted immutable views
(`IPrefabRig`, `IArrayView<T>`). Within `plugins/Assets/`, cached borrows are
invalidated by `ClearCache()` or device-loss recovery.

ECS `Registry::Get<T>`, `Query::Get<T>` and `ExtensionServices::Get<T>` keep
their optional references: their use is confined to one system invocation.

### 3.4 Engine capability surface

`Engine` exposes operations, not the mutable objects it owns. The getters that
handed out `FramePlan&`, `PoseUploadQueue&`, `ArticulationSystem&` and
`ECS::Registry&` are gone; each had a different reason to be wrong, and the
replacement is chosen by semantics rather than by a blanket naming rule.

| capability | shape | why |
| :--- | :--- | :--- |
| frame schedule | `Steps() const noexcept -> std::span<const FrameStep>` | read-only view of the core composed order built by internal `SystemWiring` against core anchor names; external callers schedule work through `IPlugin` frame callbacks. |
| entity lifecycle | `Entities() -> IEntities*` (`Zahlen/COM/IEntities.hpp`) | `Despawn` marks `PendingDestroy` so `SceneCleanup` releases Jolt bodies, miniaudio voices, and GPU buffers and notifies `IEntityLifecycle` listeners; `Attach` and `Detach` route replacements through ECS component retirement policies. `Get` and `Unique` return mutable `T*` pointers (`Unique` returns `nullptr` when zero or multiple entities own `T`). |
| in-frame mutations | `Commands() -> ECS::EntityCommandBuffer&` | systems declare `ECS::EntityCommandBuffer&` in their signature and `SystemGraph` resolves it from `carrier.ecb`; external frame steps record into the same ECB. Playback is `MainECBPlayback`, immediately followed by `SceneCleanup`. Synchronous creation/destruction inside `Tick` is prohibited. |
| skinning / articulation | no public accessor | simulation-to-render pose uploads and the articulation solver are engine-internal. |

`Engine.hpp` forward-declares `ECS::Registry` and `ECS::EntityCommandBuffer` and
does not include `<Zahlen/ECS/ECS.hpp>` or `<Zahlen/Engine/PoseUploads.hpp>`.
Engine implementation headers live under `src/Engine` and are included locally;
no engine-internal directory is exposed to build-tree or installed consumers.
External code uses the public COM capabilities, `IEngine::Services()`, and
`IPlugin` libraries rather than engine implementation headers.

### 3.5 Frame outcome

`FrameContext` is read-only frame data (`fixedSteps`, `alpha`); it carries no
error state. A frame step returns `std::expected<void, FrameError>`: the actual
`FrameError` (device loss, swapchain recreation, an assertion, or a
`FrameError` with nothing richer to report) travels as `std::unexpected`.
`FramePlan::Execute` stops at the first failing step and returns that error;
`Engine::AdvanceFrame` and `Engine::FinishFrame` forward it, and
`Engine::Tick` returns it so the detail reaches the host unchanged --
`Engine::Run`, `Application::Run` and the editor propagate that same
`FrameError` rather than substituting a generic one. Success is empty
`COM::Result<void>`. A host that deliberately ignores the
outcome spells it `(void)engine.Tick(dt);`.

### 3.6 COM ABI surface

`Zahlen/Core/COM/` is the vocabulary and protocol for objects that live in one
shared library and are consumed from another. It exists so an API consumer does
not have to agree with the engine about a standard-library layout: no STL
container object, allocator or exception crosses the boundary.

| header | contents |
| :--- | :--- |
| `Types.hpp` | `Error`, `StringView`, `Span<T>`, `Option<T>`, `Result<T>` / `Result<void>` -- fixed-layout values that convert to and from `std::string_view`, `std::span`, `std::optional` and `std::expected`, using `SafeSentinel<T>` (`nullptr` or `T{}`) on empty/error states. `Result<T>` requires a standard-layout, trivially copyable `T`; both variants keep the `E` they failed with (`COM::Error` unless a narrower enum is asked for) on failure. |
| `ArrayView.hpp` | `IArrayView<T> : IObject`, a refcounted immutable span view (`Items() -> Span<const T>`), plus `MakeArrayView`, `MakeCharArrayView`, `AdoptArrayView`, `CollectArrayView`, and `CollectStringView` so variable-length sequences cross the boundary without two-pass size-probe out-parameters. |
| `Chain.hpp` | `ChainInNode`, `ChainTypeID<T>()`, caller-side `COM::InChain(...)`, and callee-side `COM::DispatchInChain`. Non-intrusive `sType`/`layoutHash`/`size`/`pNext` input linked lists keep plain value structs standard-layout while allowing configuration and resource descriptors to evolve without shifting vtable slots or reading past caller-owned structs. |
| `IObject.hpp` | `InterfaceID` and the three virtuals (`AddRef`, `Release`, `QueryInterface`). `InterfaceIdOf<T>()` combines the 64-bit hash of the canonical type name with the 64-bit `InterfaceSignatureHash<T>()` of its virtual method signatures and fixed-value layouts, so there is no GUID registry, no IDL, and no silent vtable drift across `QueryInterface`. `Query<T>()` is a caller-side template. |
| `Contract.hpp` | `EntryPointWitness<Fn>::Seal` and `ResolveVerifiedSymbol<Fn>(library)`. The seal is a distinct mangled symbol, so a host that resolves it by `dlsym` has proved the DSO was compiled against the same declaration of `Fn`. |
| `Reflect.hpp` | `Implements<Derived, Interfaces...>` and `AuditInterfaceABI<I>()`. Reflection walks the whole base graph to build `QueryInterface`'s dispatch; there is no interface map, no switch and no macro. |
| `Ref.hpp` | `Ref<T>`, an owning reference. `Adopt` takes a reference `QueryInterface` already added; the explicit constructor adds one. Assignment acquires before it releases. `VerifyAndAdopt<T>(T* raw)` re-asks the object for `T` through its own `Query` before adopting it, so a pointer that is not really a `T` comes back null instead of being called. |

An interface is a pure abstract class deriving **non-virtually** from `IObject`,
with no virtual destructor and `noexcept` methods. `AuditInterfaceABI<I>()`
enforces that at compile time, and it audits the **whole** signature, forbidding
all out-parameters (only `IObject`-derived pointers, `const T*`, `const T&` to
fixed-layout `T`, fixed-layout values, and callback `void*` cookies following a
function pointer may appear in parameters):

| position | rule | why |
| :--- | :--- | :--- |
| return | `void`, any pointer, or standard-layout **and** trivially copyable | a reference return is rejected: the boundary cannot say how long the referent lives, which is what refcounting a pointer is for; fixed outputs return `Result<T>` and variable-length or multi-slice outputs return refcounted `IObject` views |
| parameter | fixed-layout value, `const T&` / `const T*` to fixed-layout `T`, `IObject`-derived pointer, function pointer, or `void*` cookie immediately following a function pointer | COM methods have zero out-parameters (`T*` / `T&` / `void**` outputs are rejected at compile time by `AuditInterfaceABI`), eliminating two-pass size-probe TOCTOU races and uninitialized caller scratch buffers |

An `IObject`-derived pointer parameter (`const` or mutable) and a `void*`
userdata cookie paired with a callback function pointer are accepted; raw
mutable pointers to value structs (`T*`) and double pointers (`void**`) are
rejected so every output travels through the return value. With no
virtual inheritance each interface branch has its own `IObject` subobject, so
`Implements` aggregates the interface branches itself: one declaration of the
three virtuals is then the final overrider for every branch. Interfaces are
listed once, as template arguments, and the reflected dispatch covers interfaces
reached through interface inheritance as well as the direct ones.

`InterfaceIdOf<T>()` hashes the canonical AST name from `identifier_of` and
its declaring scopes, never compiler display text. `IEntities` uses the same
name for consumer components and engine component lookup; the ECS dynamic
path hashes the exact name supplied over the boundary. Specializations encode
the template and tagged arguments, including integral/enum values, qualifiers,
pointers and arrays. Anonymous or local scopes, unsupported type forms (such as function types) and unsupported template
arguments (such as pointer and structural-object values), fail at compile time
rather than being given an ambiguous identity. Such types must be moved to a
named namespace or use the explicit raw API with a caller-chosen name.

This changes interface IDs wherever the old display spelling differs, and
changes template component names; rebuild the engine and all consumers together
and migrate any persisted IDs/names. Neither the 128-bit interface hash nor the
32-bit ECS hash is collision-proof. Different compiler ABIs, standard library
inline namespaces and platform-dependent type aliases can still differ; the
canonical grammar is not an ABI compatibility guarantee.

The reflection library has **no domain**: it gained only generic primitives --
`CanonicalTypeName<T>()` in `CanonicalName.hpp`,
`FunctionTraits<Fn>` in `Callable.hpp`, entity/scope/template-argument
descriptors plus opaque `EntityToken` in `Entity.hpp`, and
`MethodSignature<Return, Noexcept, Parameters...>` plus
`ForEachMethodSignature<T>(f)` in `Class.hpp`, next to the existing
`ForEachBase`. `MethodSignature` and `FunctionTraits` report return and
parameter types, language qualifiers, identifiers and enclosing scopes, with no
implicit object parameter; they do not know that any of them means anything.
Every ABI policy decision -- `ReturnCompliant`, `ParameterCompliant`,
`MethodCompliant`, `AuditInterfaceABI<I>()`, `AuditFunctionABI<Fn>()`, and
consteval Itanium C++ ABI symbol encoding plus typed DSO resolution
(`MangleFunction<Fn>()`, `ResolveSymbol<Fn>()`) -- lives in
`Core/COM/{Reflect,ItaniumMangle}.hpp`. `check_reflection_boundary.py` keeps
the raw `std::meta` tokens inside `Reflection/`, so COM consumes plain types,
bools, strings and opaque tokens and never a reflection `info`.
Zahlen already hard-requires `-freflection`, so there is no non-reflection
fallback and no second code path.

Wiring an engine-owned object to this root (and exposing it across
`libzahlen_engine.so`) is a separate increment; this section defines the
boundary, not the first tenant.

### 3.7 The COM boundary

`Zahlen/COM/` is the engine as a consumer outside `libzahlen_engine.so` sees
it. `Core/COM/` is the mechanism; this is the surface built on it.

| header | contents |
| :--- | :--- |
| `Types.hpp` / `GraphicsTypes.hpp` | GPU resource, orthogonal material (`MaterialConfig` with `AlphaMode`, `Material::Clearcoat`, `Material::Transmission`, `Material::Iridescence`, `Material::Sheen`, `Material::Anisotropy`, `Material::Specular`, `Material::BakedLighting`, `Material::EnvironmentReflection`, `MaterialSamplerOverrides`, `MaterialTransformOverrides`), 2D/cube texture (`Texture2DCreateInfo`, `TextureCubeCreateInfo`, `EnvironmentRadianceInfo`, `CapturedImage`; shared `TextureFormat`/`MipMode`/`TexturePixelElement` live in `Zahlen/Render/Types.hpp`), canonical procedural mesh stream descriptor (`ZHLN::MeshStreams`, aliased by `SceneCache::MeshStreams` and `MeshUpload::Streams`), and static asserts keeping reused value types fixed-layout |
| `IEngine.hpp` | session lifecycle (`IsRunning`, `ProcessEvents`, `RequestClose`, `Tick`, `ClearScene`), the completed frame counter (`CurrentFrame`), and borrowed accessors for the core capability interfaces (`Graphics`, `Entities`, `Simulation`, `Audio`, `Actions`, `State`, `Services`, `Scheduler`, `Events`, `WindowHost`) |
| `IWindowHost.hpp` | OS window lifecycle/extents/focus, cursor and mouse capture, clipboard, file-drop callbacks, and physical host input (`HostInputInfo` from `HostTypes.hpp`). `IEngine` lends it when the session is windowed, and a headless engine lends none, so `WindowHost()` and `Borrow<IWindowHost>()` return null there |
| `IGraphicsDevice.hpp` | resolution, viewport, keyed `ApplySettings` / `GetSetting` / `ReadSettingsSnapshot` (full `GraphicsSettings` or sub-slices), `GetDeviceInfo`, `DeviceGeneration`, synchronous `RecreateGraphicsDevice` (with virtualized handles surviving recreation), direct `AllocateBuffer` / `CreateBuffer` / `UpdateBuffer` (with `contiguous_range` typed inline bridges), unified anonymous texture allocation (`CreateTexture` over `Texture2DCreateInfo` chain with `TexturePixelElement` format-inferring `contiguous_range` bridges, `CreateTextureCube`, `CreateRenderTexture(extent, format)`), `SetEnvironmentRadiance`, `MaterialID`-keyed material lifecycle & inspection (`GetMaterial`, `AcquireMaterialView` -> `IMaterialView`), stream meshes (`UploadMesh`, `DestroyMesh`), mesh registries, BLAS builds, `AcquireCapturedImage` -> `CapturedImage` (`extent`, `format`, AddRef'd `IArrayView<uint8_t>* pixels`), inline `CaptureFrame()`, `ReadPipelineBinaryData`, and immediate-mode UI submission (`SubmitUI` takes a `UISubmitInfo` from `UISubmit.hpp` and copies its geometry during the call) |
| `IEntities.hpp` | unified type-erased ECS operations (`IsEngineComponent`, `Attach`, `Get`, `Detach`, `ListEntitiesWith`, `Slice`), reflected fixed-layout `ZHLN::Components` with ECS component retirement hooks, and consumer-side typed templates |
| `IEntityLifecycle.hpp` | `IEntityLifecycle` teardown listener contract (`OnEntitiesPendingDestroy`, `OnSceneClearing`) for optional runtime services managing external per-entity resource bindings |
| `IServiceRegistry.hpp` | type-keyed COM service container accessed via `IEngine::Services()` (`Register`, `Unregister`, `Query<T>`) for host and plugin services |
| `ISceneResourceCache.hpp` | optional runtime service interface (implemented by `zahlen_plugin_assets`) for deduplicated primitive meshes (`PrimitiveRecipe`), caller-keyed stream meshes (`ZHLN::MeshStreams`, aliased as `SceneCache::MeshStreams`), and inline materials with internal entity-lease auto-retirement (`BindEntity`, `RebindEntityMesh`, `BindEntityLODs`) via `IEntityLifecycle` |
| `ITextureCache.hpp` | optional runtime service interface (implemented by `zahlen_plugin_assets`) for name-keyed, reference-counted 2D texture caching over `Texture2DCreateInfo` chains (`AcquireTexture` with `contiguous_range` format-inferring bridges, `RetainTexture` / `ReleaseTexture`) |
| `ISimulation.hpp` | role-named rigid-body (`CreateStaticBody`, `CreateDynamicBody`, `CreateKinematicBody`) and character (`CreateCharacter`) creation over shapes (`Box`, `Sphere`, `Capsule`, `Cylinder`, `Plane`, `TriangleMesh`, `CollisionShapeID`, `HeightField`, `Compound`) and role-legal modifiers (`Pose`, `DynamicMotion`, `SurfaceMaterial` / `PhysicsMaterialID`, `CollisionFilter`, `MovingBroadphase`, presence-based `Sensor`, `CharacterBody`), raycasts, shapecasts, overlaps, velocities, kinematic poses, collision filters, per-step contact and trigger event queries (`ContactEvents`, `TriggerEvents`), `IsSensor`, `EntityForBody`, and debug geometry |
| `IAudioDevice.hpp` | chained `PostEvent` (`AudioEvent`) and `CreateVoice` (`Audio::Voice` + encoded-bytes span returning `Result<VoiceID>`) plus voice playback, volume, looping and spatial position controls |
| `IAssetLibrary.hpp` | optional runtime service interface (implemented by `zahlen_plugin_assets` and queried from `IEngine::Services()`) providing `AssetHash`, prefab cache interrogation (`GetPrefabBounds`, `PrefabRevision`, `AcquirePrefabRig` -> `IPrefabRig`), role-named `Instantiate` / `InstantiateStatic` / `InstantiateDynamic` / `InstantiateKinematic` over orthogonal `COM::InChain` slices, GPU replacement (`ReplacePrefabGPUResources`), and environment-image registration. CPU primitive generation is available through `<Zahlen/Render/GeometryPrimitives.hpp>` and stream uploads through `<Zahlen/Render/MeshUpload.hpp>` |
| `IActionContext.hpp` | action-map setup, direct `AddBinding` / `RebindAction` / `BindSeatDevice`, chained `ActionMapConfig` / `ActionConfig` / `InputRoutingConfig`, default-binding snapshots/resets, virtual actions and physical state |
| `IState.hpp` | engine-level `CullingStats` readback, reset, and `SetCullingEnabled` / `SetFreezeFrustum` toggles |
| `ICapabilityHost.hpp` | `ICapabilityHost`, one virtual `Borrow(InterfaceID) const noexcept` plus the `Borrow<Iface>()` template. `IEngine` and `ILogicWorld` both derive from it, so an `IPlugin` handed a host runs unchanged in either. `Borrow` and `QueryInterface` both answer null for an interface the host does not lend: a headless `IEngine` lends no `IWindowHost`, an engine whose audio context did not initialize lends no `IAudioDevice` or `IAudioPost`, and `ILogicWorld` lends neither a graphics device nor a window. |
| `IPlugin.hpp` | `IPlugin` (`OnStart` / `OnStop` on `ICapabilityHost*`), the optional `IPluginTick` / `IPluginBeforeRender` / `IPluginAfterTick`, `CreatePlugin`, `CreatePluginFrom` and `ReportPluginConfigError`. |
| `EngineFactory.hpp` | `ZHLN::COM::CreateEngine(const ChainInNode* configChain, ILogger* logger)` (`AppConfig`, `WindowConfig`, `RenderConfig`, `PhysicsConfig`), the single exported factory symbol, plus the `EngineConfig` structs and the owning `ZHLN::CreateEngine` spelling. No error registry parameter: the engine mints its own, and IEngine exposes no accessor for it |

One `Engine` allocation implements the capability interfaces, so `engine->Graphics()` and
`engine.cast<IGraphicsDevice>()` reach the same subobject of one allocation. The
accessors are **borrows** and must not be released; `Query` / `As` take a
reference the way COM expects.

**Extensible input descriptors via non-intrusive reflected chains.** Raw aggregate
descriptors passed directly in vtable slots freeze forever or break binary
callers when fields are appended, while append-only builder vtables accumulate
combinatorial setter debt. Instead, configuration and descriptor-taking vtable
slots accept `const ChainInNode*`. Callers pass plain standard-layout structs
(`COM::InChain(appCfg, winCfg, renderCfg)`), and the engine validates each node's
`sType` (`CanonicalTypeName<T>()`), `size`, and leaf-recursive
`Reflect::LayoutHash<T>()` before reading it. Shipped node structs remain
frozen -- new fields ship in new extension structs chained via `pNext` -- while
`LayoutHash<T>()` catches accidental inner-struct drift with
`Error::LayoutMismatch` and unknown extensions with
`Error::UnsupportedExtension`. Fixed outputs return `Result<T>` directly, while
multi-slice or variable-length outputs return refcounted immutable COM view
objects (`IArrayView<T>`, `IMaterialView`, `IPrefabRig`,
`IVirtualFile`). Single-struct ergonomics remain inline methods compiled in the
consumer's own TU.

There is no `extern "C"`, no IDL and no dispatch struct. GCC and Clang both
implement the Itanium C++ ABI, so the mangled name, the vtable layout and the
calling convention already agree:
`ZHLN::COM::CreateEngine(const ChainInNode*, ILogger*)` is defined in the shared
library, undefined in every consumer, and carries no default arguments. What
the boundary refuses to carry is the *standard library*, not C++ itself. Each
export sits under the `ZHLN_0.1` symbol version node in `cmake/zahlen_engine.map`,
so a DSO that does not provide the expected symbols is refused by the dynamic
loader at startup rather than by a runtime comparison.

`ZHLN::COM::CreateEngine` returns `Result<IEngine*>`, not `Result<Ref<IEngine>>`:
`Result<T>` carries `T` by value and therefore requires a trivially copyable
`T`, which a reference-counting handle is not. `CreateEngine` is inline, so
it runs in the consumer's translation unit and may use `std::expected<Ref<IEngine>,
COM::Error>` freely -- that type is built and consumed on one side and never
crosses.

Every method is `noexcept`, which costs nothing to honour: Zahlen compiles with
`-fno-exceptions -fno-rtti`. The same flags are why `QueryInterface` is a reflected
`static_cast` chain rather than `dynamic_cast`.

**The ECS seam.** A virtual function cannot be a template, so the vtable
carries one unified set of type-erased operations (`IsEngineComponent`, `Attach`,
`Get`, `Detach`, `ListEntitiesWith`, `Slice`) keyed on a component's canonical type
name (whose 64-bit hash matches `Reflect::TypeKey<T>()`) and recursive leaf
`LayoutHash<T>()`, and `IEntities` rebuilds the typed API (`Attach<T>`,
`Get<T>`, `Detach<T>`, `EntitiesWith<T>`, `UniqueEntity<T>`) from inline
templates that compile in the consumer's own TU. Every fixed-layout struct in
`ZHLN::Components` is published directly to its typed ECS slot via
`Registry::SetPolicy<T>` (releasing owned Jolt/audio/GPU handles via
component policy retirement hooks on overwrite, detach, or entity destruction);
unpublished native components and short-name aliases are refused, while
consumer-defined components auto-register dynamic raw byte storage -- hence the
`Component` constraint.

Interface IDs combine the 64-bit hash of the qualified type name with the
64-bit `InterfaceSignatureHash` of the interface's virtual methods and fixed
struct layouts, so adding or evolving a capability interface needs no GUID and
no registry while rejecting mismatched vtable contracts at `QueryInterface` time.

**Two tiers: the wire and the header.** An interface here has a virtual tier
and a non-virtual tier, and they answer to different masters. The virtuals are
the wire protocol: vtable slots that two separately compiled binaries must
agree on byte for byte, restricted to pointers and fixed-layout values with
zero out-parameters. The non-virtual members above them are ordinary inline
code that the *consumer* compiles from this header into its own TU (so callers
write `engine->Entities()->Attach(...)` directly rather than wrapping handles
in stateless view temporaries). They may
allocate, they may name `std::expected`, `std::optional`, `std::vector` and
`std::string`, and none of it reaches the library -- variable-length results
arrive as a refcounted `IArrayView<T>*` whose `Items()` span is copied into the
caller's `std::vector` or `std::string` before `Ref` releases the view on the
producer's allocator. Virtual slots never carry a `*Raw` suffix (enforced by
both `AuditInterfaceABI<I>()` and `configure/check_com_boundary.py` Rule 5):
when parameter lists differ, the inline helper overloads the same name directly
(`Attach`, `Detach`, `Get`, `Slice`, `Borrow`, `Publish`, `Instantiate`,
`CreateStaticBody`, `RegisterSystem`, `AcquireMaterial`, `CacheClip`); when the
wire virtual and inline helper take the same arguments and differ only in return
type, the virtual uses a verb-distinct wire name (`Acquire*` for AddRef'd
sub-interfaces such as `AcquireVirtualFile`, `AcquirePrefabRig`,
`AcquireMaterialView`, `AcquireCapturedImage`, `AcquireResponse`,
`AcquireVirtualMachine`; `List*` / `Read*` / `Query*` / `Export*` / `Serialize*`
/ `*Buffer` for `IArrayView<T>*` snapshots; `ExecuteChunk` for `IVirtualMachine`;
and `QueryInterface` on `IObject`). `*View()` remains reserved for inline helpers
returning an owning `Ref<IArrayView<T>>`.

So the restatement that the ABI forces is a wire detail, not the API. Infallible
variable sequences cross directly via `IArrayView<T>*` (`ListWindows`,
`ListEntitiesWith`, `QueryBodiesInSphere`, `ReadContactEvents`, `ReadTriggerEvents`,
`ExportBindings`, `ReadSettingsSnapshot`) and surface in the header as plain
`std::vector<T>` / `std::string` or zero-copy `Ref<IArrayView<T>>` (`*View()`),
while fallible variable sequences cross via `Result<IArrayView<T>*>`
(`ReadClipboardText`, `ReadPipelineBinaryData`, `ReadLastErrorDetail`,
`SerializeTOML`, `RasterizeDataBuffer`, `RasterizeVirtualFileBuffer`) and surface as
`std::expected<std::vector<T> | std::string, E>`. `GamepadState` is the one thing that
genuinely does not cross, because `std::bitset` is built out of a base class
in libstdc++ and is therefore not standard layout -- the scalar queries answer
the same questions.

Queries such as `BodyPosition`, `DescribePrefab`, and
`FindEnvironmentImage` return `COM::Option<T>`, a value plus a presence flag with
a fixed layout. It converts to `std::optional<T>` in the caller's translation
unit, as `COM::Result<T, E>` converts to `std::expected<T, E>`. The COM
wire types, not their standard-library counterparts, cross the vtable boundary.
There is no separate overload differing only in return type.

`E` is the API's own vocabulary, not a universal carrier. The default is
`COM::Error` -- the protocol's failures (null argument, chain layout mismatch,
invalid descriptor) plus `SubsystemFailure`, which says "the engine failed
inside a subsystem and the reason is in the log" -- and an interface that has
something more useful to say declares its own enum next to the method that
returns it. `COM::ErrorMessage(e)` reads the reflected `Description` annotation
of an enumerator and returns a `std::string_view` into the compile-time table;
`COM::FormatError(e)` composes `Enum::Member: message` when a caller has decided
it wants text. Neither allocates inside a `Result`, and a `Result` never holds a
`std::string` or a `std::error_code`.

The engine's own error model (`src/Core/Error.hpp`, `src/Core/ErrorCode.hpp`) is
*not* in this SDK surface. It lives under `src/Core/` -- the private half of
this same Core layer, beside `Pages.cpp` and `SharedLibrary.cpp` -- and carries
each enum's `.rodata` descriptor inline with no runtime registry or exported
symbols. It crosses to the public vocabulary through `src/Core/ErrorBridge.hpp`
at the one seam allowed to know both, and is never installed.
`configure/check_public_header_purity.py` fails the configure if any installed
header includes one of those files again.

Repeated strings -- log channels, categories, the names a plugin registers --
use `ZHLN::StringID` (`include/Zahlen/Core/StringID.hpp`): 4 bytes, interned in
a process-wide engine-owned table, resolved to a `std::string_view` with no
allocation and formatted straight into a format context. Unique
per-occurrence payloads stay in `FixedString` (`String64`/`String256`), which is
what the COM record structs already use.

`AuditInterfaceABI` therefore inspects the virtual members only. That is not a
loosening: a non-virtual inline member occupies no vtable slot, emits no
cross-library symbol, and is as invisible to the ABI as the member templates
the audit already skipped. The rule the audit now trusts rather than checks is
that a non-virtual member declared in an interface must be *defined* in that
header; one defined inside the library would be a cross-boundary symbol that
no longer passes under the audit's eye. Enumerating virtuals is a language
property, so `ForEachVirtualMethodSignature` lives in Reflection next to
`ForEachMethodSignature`, and the policy built on it stays in `Core/COM/`.

No virtual at this boundary takes a default argument: a default is baked into
the caller's TU, so changing one would silently change already-compiled
consumer code while the vtable stayed valid. The inline tier on `struct I*` is
deliberately minimal and holds only `<T>` type-erasure bridges, concept-checked
chain/aggregate builders, and `+1` ownership adopters (`Ref<T>::Adopt`,
`AdoptArrayView`, `CollectArrayView`). Inline bridges never swallow `Result`
via `.ValueOr(`, never define `Try*` twins (enforced by
`configure/check_com_boundary.py` rule 6), expose one canonical spelling per
operation (e.g. `IGraphicsDevice::ApplySettings` / `GetSetting<Field>` /
`SnapshotSettingsView` / `GetDeviceInfo` / `GetMaterial`), and omit trivial field extractors (callers
read `Action(id, seat).down` / `.pressed` / `.x` / `.Value2D()` directly) or
legacy positional overloads when an aggregate struct supports designated
initializers.

**`Instantiate` is the exception to count-then-fill.** The engine's
`InstantiatePrefab` treats its out-buffer as a *recording* device, not a dry
run: passing it a null buffer still spawns the whole prefab and merely discards
the ids. Asking it for a count and then asking again for the entities would
spawn twice. The inline overload instead sizes its vector from `PrefabInfo`
-- root, one entity per part, one more per part when the spawn asks for
emissive virtual lights, one per punctual light -- calls the wire method once,
and shrinks to what came back. The virtual's comment says so in as many words,
because the shape invites the wrong habit.

**Importer registration seam.** Every format decoder (glTF, BSP, StudioModel)
lives in `plugins/`, a layer *above* `libzahlen_engine.so`, so the engine links
no third-party format libraries. `IAssetLibrary` bridges that boundary without
inverting the dependency direction: plugins register `IAssetImporter` instances
in `OnStart` (`RegisterImporter`) and remove them in `OnStop`
(`UnregisterImporter`). `LoadPrefab` checks the cache first when no option
chain is supplied, selects the most recently registered matching importer by
extension or explicit `formatOverride` parameter, forwards format-specific
options intact, and delegates to `IAssetImporter::LoadFromVirtualPath`
(`LoadFromBytes` is its byte-backed counterpart). Role-named
`Instantiate*(StringView, ...)` overloads build on top of `LoadPrefab` in the
inline tier.

Value headers were split out so a consumer of this boundary does not compile the
subsystem behind it, the way `Values.hpp` was split out of `Physics.hpp`:
`Audio/Values.hpp` (`AudioEvent`, `Audio::Voice`) and `Input/ActionValues.hpp`
(`ActionID`, `ActionState`, `InputBinding`). Prefab and primitive spawning cross
via role-named prefab entry points and frozen orthogonal COM slices in
`COM/AssetTypes.hpp` (`PrefabSpawnFlags`) alongside
`Physics::Pose`, `Physics::DynamicMotion`, `DrawFlags`, `MaterialID`,
`MaterialConfig`, `Physics::SurfaceMaterial` / `Physics::PhysicsMaterialID`,
`Physics::MovingBroadphase`, `Physics::Sensor`, and `Physics::CollisionFilter`,
rather than a monolithic aggregate struct, so future spawn capabilities and
material evolution never shift existing slice layouts.

## 4. Deferred Render Graph Topology

The renderer executes a multi-pass pipeline managed by a compile-time type-checked frame graph:

```
[ ShadowPass ] ──> [ MainPass (G-Buffer) ] ──> [ DecalPass ]
                                                      │
                                                      ▼
[ TranslucentPrePass ] ──> [ GtaoPass (half-res AO) ] <──┘
         │
         ▼
[ LightingPass (Clustered/RTR) ] ──> [ ReflectionPass (SSR/RTR) ]
                                             │
                                             ▼
[ ForwardPass (Particles/Fog) ] <── [ TranslucentReflectionPass ]
         │
         ▼
[ BloomPass (Kawase Dual-Filter) ] ──> [ Anti-Aliasing (FXAA/SMAA) ]
                                                       │
                                                       ▼
                                              [ BlitPass & ImGui / UI ] ──> [ Swapchain ]
```

* **ShadowPass**: Renders directional Cascaded Shadow Maps (CSM) in one multiview pass, then every shadow-casting point/spot light into tiles of a single 2D depth atlas (`features/ShadowAtlas.hpp`): one tile for a spot, six for a point's cube faces. Tile size falls off with distance and tiles whose light and casters did not move are reused, so a light that loses the ranking contest loses resolution rather than its shadows.
* **MainPass**: Writes primary G-Buffer channels (`SceneColor`, `Velocity`, `NormalRoughness`, `Depth`).
* **DecalPass**: Projects screen-space decals directly onto the G-Buffer before lighting.
* **GtaoPass**: Half-resolution GTAO horizon search for the AO-only GI modes (3/4), writing a single-channel R8 target that the lighting pass depth-weighted-upsamples. Sample AO / SSGI gather and spherical harmonic sky irradiance stay inline in the lighting pass (an earlier full-screen ambient pass was removed: it wrote an HDR intermediate that lighting immediately re-sampled). The occlusion factor modulates only indirect light: the lighting pass applies it to the SH/gather ambient term and passes it in the lighting target's alpha, where the reflection pass applies it to specular IBL; direct sun and point/spot terms carry their own shadow visibility instead.
* **LightingPass**: Computes direct sun lighting, clustered point/spot/area (LTC) lights, and ray-traced shadows.
* **ReflectionPass**: Evaluates Screen-Space Reflections (SSR) or Hardware Ray-Traced Reflections (RTR).
* **TranslucentPrePass & TranslucentReflectionPass**: Evaluates scene reflections for glass and refractive surfaces.
* **ForwardPass**: Draws particle emitters, volumetric fog integration, and transparent quads.
* **BloomPass**: Dual-Kawase downsampling and upsampling blur pyramid.
* **Anti-Aliasing**: Applies FXAA or SMAA.
* **BlitPass**: ACES tonemapping, vignette, immediate-mode UI rendering, and presentation.

---

## 5. Reflection-Driven Lua State Management (`plugins/Lua/`)

* **State-Only Contract**: C++ ECS components (`std::is_trivially_copyable_v`) and reflected structs are the sole source of truth. Lua chunks run only at initialization, scene/asset recipe evaluation, file-watch hot-reload (`config/graphics.lua`), or explicit console `patch` commands — never inside a per-frame `TickUpdate`.
* **Hermetic Sandbox & Transactional Patching**: `Lua` evaluates plain-text Lua in an isolated VM (never opening `ffi`/`io`/`os`/`package`/`debug`/`jit`, enforcing deterministic instruction and memory budgets), hydrating staging copies first so invalid fields or types roll back without mutating live engine state.

---

## 6. Asset Cooking & Virtual File System (VFS)

1. **Graph Generation**: `zcook ninja` scans the asset root and writes `assets.ninja` -- the graph of its own invocations. The cooker generates the plan it is about to execute, for the same reason it reads the manifest it cooks from: a rule and the subcommand it names cannot drift when one program owns both. The graph regenerates itself when a source file, an exported manifest, or zcook itself changes.
2. **Source Models**: Blender `.blend` files in `./blender/` are scanned, and `scripts/export_metadata.py` -- run inside Blender by `scripts/run_blender.py`, because only Blender's Python can open a `.blend` -- writes the level's manifest.
3. **Intermediate Extraction**: Uncompressed binary metadata (`.bin`) and textures are emitted into `resources/intermediate/<level>/`.
4. **Ninja Parallel Compilation**: `zcook` compiles meshes (`.zmesh`), animations (`.zanim`), and textures (`.ztex`) in parallel. The virtual-path to cooked-file map is `build_assets/manifest.txt`, written by the generator and read only by `zcook pak`.
5. **Archive Packing**: `zcook pak` packs all cooked targets into `data/base.pak` (Zstandard compressed archive).
6. **VFS Loading & Plugin Filesystem Boundary**:
   * `FS::VirtualFileSystem` (and its COM capability facade `IAssetLibrary`) is the single virtual-asset read boundary for the engine and all plugins. `Open` / `OpenVirtualFile` return a move-only RAII `VirtualFile` / `COM::Ref<IVirtualFile>` holding either a zero-copy pinned `.pak` slice or an owned loose-file byte buffer; `ReadBytes`, `ReadText`, `FileSize`, `LoadSync`, and `LoadAsync` return typed `std::expected<..., FS::VFSError>` with the VFS's own enum.
   * **The engine neither resolves paths nor owns asset caches.** `libzahlen_engine.so` stores no file source, mount table, prefab cache, or named texture table. Runtime prefab, primitive/material, and named-texture caching lives outside the core DSO in `plugins/Assets/` (`zahlen_assets` / `zahlen_plugin_assets`), which registers `IAssetLibrary`, `ISceneResourceCache`, and `ITextureCache` on `IEngine::Services()`. Host-side filesystem and importer wiring lives in `ZHLN::Host::HostAssets` (`app/include/App/HostAssets.hpp`), implementing `IAssetFileProvider` and `IAssetImporters` over `FS::VirtualFileSystem` (`extensions/FileSystem/`, static target `zahlen_filesystem`, zero `ZHLN_API` symbols in `cmake/zahlen_engine.map`). `ZHLN::App` creates `HostAssets` on demand, exposes `Files()` and `Importers()`, and registers both on `IEngine::Services()` before starting layers. Every host and asset-format plugin that uses `VirtualFileSystem` links `zahlen_filesystem`, while the underlying `TaskSystem` comes from `libzahlen_engine.so`.
   * Hosts own mount policy (`MountPak`, and `IAssetFileProvider::MountDirectory(hostPath, virtualPrefix, caseInsensitive)`) and process-directory discovery (`FS::Paths::FindDataFile`, `CacheDir`, etc.).
   * **The archive format is not a caller's business**: the `.pak` header, table-of-contents entry, compression codes and format version are `extensions/FileSystem/PakFormat.hpp`, private to the filesystem subsystem. `VFS.hpp` neither includes it nor names it, and `VirtualFileSystem`'s mounts, catalog, directory index and archive list live behind `VirtualFileSystem::Impl`, so changing the archive recompiles `extensions/FileSystem` rather than every consumer of a virtual path. Writing an archive needs no layout either: `FS::BuildPak({ .virtualPath, .data })` takes pairs and returns bytes, and `AssetCooking::PackArchive` (`zcook pak`) is a forwarding name for it.
   * **Plugins never touch the host OS filesystem directly**: `plugins/AssetCooking`, `plugins/Fonts`, `plugins/glTF`, `plugins/BSP` (`SourceVFS`), `plugins/SVG` (`ISvgRasterizer` / `SVG.hpp`), and core `plugins/Lua/Lua.hpp` read exclusively through `FS::VirtualFileSystem`, `IAssetLibrary`, or caller-supplied byte spans — never `<filesystem>`, `<fstream>`, `FS::Paths`, CWD probes, or resvg file/system-font APIs. Lua script sources enter through exactly two doors: `FromAsset` (engine VFS) and `FromString` (in-memory text or byte spans); there is no Lua disk-open wrapper. Text-only chunk loading also rejects the ESC bytecode signature explicitly, since LuaJIT does not validate bytecode. The one opt-in host-only convenience header (`plugins/SVG/File.hpp`) is forbidden inside `plugins/` by `configure/check_plugin_fs_boundary.py`.

---

## 7. Three.js / TypeScript Porting Reference Guide

When porting prototype gameplay or math logic from a **TypeScript + Three.js + React** codebase into Zahlen:

| Property | Three.js (TS / React) | Zahlen Engine (C++) | Porting Action |
| :--- | :--- | :--- | :--- |
| **World Coordinate System** | Right-Handed, $+Y$ Up | Right-Handed, $+Y$ Up | **Direct 1:1 Mapping** |
| **Forward Vector** | $-Z$ | $-Z$ | **Direct 1:1 Mapping** |
| **Matrix Storage Layout** | Column-Major (`Matrix4`) | Column-Major (`ZHLN::Mat4x4` / Slang) | **Direct 1:1 Mapping** |
| **Matrix Vector Multiplication** | $M \cdot v$ (`v.applyMatrix4(m)`) | $M \cdot v$ (`m * v` / `mul(m, v)`) | **Direct 1:1 Mapping** |
| **Winding Order** | Counter-Clockwise (CCW) | Counter-Clockwise (CCW) | **Direct 1:1 Mapping** |
| **Box Geometry Sizes** | Full-Extents $(W, H, D)$ | **Half-Extents** $(X, Y, Z)$ | ⚠️ **Divide dimensions by 2** |
| **Clip Depth Range** | $[-1, 1]$ (WebGL) | $[0, 1]$ (Vulkan) | ⚠️ **Use `Math::CreatePerspective`** |
| **Euler Rotation Order** | Default: 'XYZ' | Default: 'YXZ' (Yaw, Pitch, Roll) | Use `MathUtils::EulerYXZ` or `EulerXYZ` |

## 8. Immediate-mode GUI (`extensions/UI/GUI.hpp` + `extensions/UI/Host.hpp`)

ImGui stays for debug overlays. In-engine UI is Clay immediate-mode: a
persistent `GUI::Context` owns its Clay layout arena and widget interaction
state directly (`std::unique_ptr<Impl>`), `BeginFrame(const UIInput&)` mints
an ephemeral move-only `GUI::Frame` capability token that gates boxes, text,
buttons, sliders and dropdowns, and `std::move(frame).End()` returns the
frame's `UIDrawData` — spans of `UIBatch` / `VertexPosition` /
`VertexSurface` the host hands back through `FrameScope::RenderUI(UIView, UIDrawData)`.
`RenderContext` is not a GUI interface and knows nothing about `GUI::Context`;
it forwards the payload to the renderer-private `UIRenderer`. The UI shader
does not import `common` and does not bind GlobalSceneRegistry. A host that
builds its UI in the UI phase (before the frame is open) drains per-frame input
with `Engine::ConsumeUIInput(dt)` and banks the `UIDrawData` view (batches,
vertices, and mouse/keyboard capture flags) by value with
`Engine::SubmitUI(std::move(ui).End())`, which `RenderSystem` composes over the
finished scene in the same frame.

```cpp
// Persistent GUI::Context owned by the host session:
gui.SetFontAtlas(hostUI.GetFontAtlas());
GUI::Frame ui = gui.BeginFrame(hostUI.ConsumeInput(dt));
ui.Box("Panel", cfg, [&]() {
    ui.Text("Hello", 16.0f);
    if (ui.Button("Reload")) { ... }
});
hostUI.Submit(std::move(ui).End());   // drawn by RenderSystem
```

A host that owns the frame outright (the UI-tree editor) calls `RenderUI`
itself:

```cpp
auto& rc = kernel.GetRenderContext();
auto began = rc.BeginFrame();
FrameScope gpuFrame = std::move(**began);
const auto target = engine.AcquireTarget(windowID); // the kernel owns the presentation seam
if (!target) { ... }                              // acquisition error
if (!*target) { ... }                             // no drawable image this frame
const auto ui = gpuFrame.RenderUI(UIView {.viewport = ..., .target = **target}, std::move(uiFrame).End());
if (!ui) { ... }                                  // hard failure (propagate it)
else if (ui->has_value()) { ... }                 // FrameSkipped: nowhere drawable this frame
std::move(gpuFrame).End();
```

`Kernel::AcquireTarget` (delegated by `Engine`; no argument means the session's
own window) is the verb that takes the frame's image for a window and opens the
command stream that window's passes record into. `GetAcquiredTarget` is the
query beside it: it answers only for an open frame and never acquires an image.
The returned `FrameTarget` identifies the exact renderer, frame, window and
acquisition. It is a non-owning value: after `EndFrame`, a window release or
rebuild, or renderer destruction, rendering through it fails instead of
adopting whatever image has since reused the slot. To render into a persistent
render texture, create a `RenderTextureID` and use
`frameTarget.ForTexture(renderTexture)`: the output still belongs to the
explicitly acquired frame's command stream. Window presenters persist; their
acquired images, layout and written state live only with the frame. The two
are not stored together in a table of versioned texture IDs.

`libzahlen_engine.so` exposes only the POD draw-batch descriptors
(`Zahlen/GUI/Data.hpp`), the `UISubmitInfo` envelope (`Zahlen/COM/UISubmit.hpp`)
that `IGraphicsDevice::SubmitUI` takes, and the `IWindowInput` seams — zero Clay
symbols, layout state, or baked font data.
`extensions/FontCodec/` (`zahlen_font_codec` / `Zahlen::FontCodec`) keeps the
packed `FNT0` wire format private behind `EncodeCookedFont` / `DecodeCookedFont`
(mirroring `extensions/FileSystem/PakFormat.hpp`), and `extensions/UI/`
(`zahlen_ui` / `Zahlen::UI`) encapsulates the opaque, immutable `FontAtlas`
handle, Clay, `GUI::Context`, `TextBuffer`, `#embed`ded `DefaultFont.zfont`,
and `HostUI`, which owns the SDF `FontAtlas` (cached through `ITextureCache`
when registered) and submits batched geometry over COM. Immediate-mode widget emission is gated behind the
move-only `GUI::Frame` capability token returned by
`GUI::Context::BeginFrame(const UIInput&)`. Core never
walks a private UI parent link: `DespawnEntity` follows
`Components::HierarchyComponent` only.

A document cannot store a C++ callback or a `float&`, so a layout that will
later load from TOML is a `GUI::UINode` tree: `kind` / `label` /
`onClickAction` / `bindProperty`, no function pointers. `RenderUITree`
walks it into `Context` calls and looks actions up in a host-owned
`ActionRegistry` (`"editor.save_scene"` → the function that runs) and
bound values in a `PropertyStore`. Preview mode invokes; Design mode
records the clicked node id (including empty Box/Row/Column hits) instead
so a builder click cannot fire Save, and tints `selectedId`.
`FindNodeById` / `InsertChild` / `RemoveNodeById` turn that string into a
live node. The tree is format-free — `plugins/TOML/UI.hpp` walks it
the same way `Scene.hpp` walks `Scene::Document`.

### Optional layer: the native editor

The native world editor (Hierarchy + Inspector) implementation is
`extensions/Editor/` (`zahlen_editor`, a library). Its dedicated executable
is `zahlen_world_editor` (output `zahlen-editor`) at `utils/editor/main.cpp`;
it links FreeCam and scene serialization without imposing those tool concerns
on `app/exec/main.cpp` or the game binary. The scene host (`zahlen-scene-host`)
and headless benchmark (`zahlen-benchmark`) are separate executables, too.
`zahlen --editor` and `zahlen --benchmark` are unknown game flags, not host
modes; run `zahlen-editor` or `zahlen-benchmark` directly. Tool-specific flags
(such as `ztest --benchmark`) remain independent.

The UI-tree editor is a second composition-root binary, `zahlen_ui_editor`
(`app/exec/UIEditor.cpp`), built only when optional layers are enabled (the document it edits,
`GUI::UINode`, is the `extensions/UI/` schema): left Hierarchy of `UINode` ids, centre canvas
`RenderUITree(..., TreeMode::Design)`, right Inspector on
`FindNodeById(tree, selectedId)`. It has no `Engine`, World or ECS: it configures
`KernelApp` with input/update/render callbacks and an atlas-rebuild callback.
`zahlen_host_runner` shares `ProcessScope` and `FramePacer` with games, while
`KernelApp` owns Kernel creation, event polling, frame acquisition/presentation,
device-loss recovery and teardown. The atlas rebuild runs only after Kernel has
created the replacement renderer and cleared its GPU caches. Preview is a second
OS window owned by the same Kernel (`Kernel::AddWindow`) and drawn by the editor:
`gpuFrame.RenderUI` into `kernel.AcquireTarget(previewWindow)`; the single
`FrameScope::End` presents every window touched in that frame. Closing the preview
leaves the editor running.

Engine-based hosts can also add a window; their 3D `BlitPrimary` passes mirror the
resolved output, and a `RenderScene` call targeting a second window re-executes
the graph for that window. The Kernel-only UI editor does neither.
G / S / R on the canvas grab, scale and rotate the selection with pixel /
15° snap; inspector sliders snap to whole pixels so layout is not float soup.

---

## 9. Runtime Directories & Distribution

The engine used to answer "where do I read/write this?" with a path relative to
the working directory: the pipeline cache at `build/cache/pipeline_cache.bin`,
the asset pack at `build/data/base.pak`, a vendor crash dump at
`gpu_crash_dump.bin`. That is correct for exactly one launch -- the one CMake
performs, since every target runs with `WORKING_DIRECTORY` set to the source
root -- and wrong for every other. Launched from Finder the working directory is
`/`, so the cache write fails and every run recompiles every pipeline; launched
from a folder the user picked, a stray `build/` tree appears there.

`src/Engine/RuntimePaths.{hpp,cpp}` is now the one place that answers it, and
it separates two regimes:

| | Dev tree | Anywhere else |
| :--- | :--- | :--- |
| **Recognized by** | the working directory is the source root, or the executable lives under `<source root>/build` | a distributed or hand-launched copy |
| **Pipeline cache** | `<source root>/build/cache/pipeline_cache.bin` | macOS `~/Library/Caches/Zahlen/`, Linux `$XDG_CACHE_HOME/zahlen/` (else `~/.cache/zahlen/`), Windows `%LOCALAPPDATA%\Zahlen\Cache\` |
| **GPU crash dumps** | `<source root>/build/cache/gpu_crash_dump.bin` | the same per-user directory as the cache |
| **`data/base.pak`** | the working directory, then `<source root>/build/data/` | `$ZHLN_DATA_DIR`, then next to the executable (a bundle's `Contents/Resources` first), then the working directory and `build/` |

`ZHLN_CACHE_DIR` and `ZHLN_DATA_DIR` override the choice in either regime. Data
lookup is first-hit-wins, and the two `build/` probes are the last ones, so a dev
tree resolves exactly what it always did.

This is policy, so it stays private to the layer that owns the process: it has
no installed header, no umbrella entry and no `ZHLN_API`, and no other layer
includes it. Pipeline binaries cross into the renderer as data, never as a
path: the kernel reads `pipeline_cache.bin` itself and hands the bytes in via
`EngineConfig::initialPipelineBinaryData`, then extracts the updated set
with `RenderContext::GetPipelineBinaryData()` before teardown and writes it
back, so the RHI works unchanged on hosts with no file system at all. There
is no `VkPipelineCache` anywhere in the renderer: `VK_KHR_pipeline_binary`
supplies per-pipeline blobs keyed by the driver's own pipeline keys, held in
`Vk::PipelineBinaryStore` and replayed or captured inside the pipeline
builders; hosts without the extension compile from scratch. A caller
that supplies its own cache bytes keeps persistence for itself; only when it
supplies none does the kernel fill in the on-disk cache and take on writing it
back. `EngineConfig::crashDumpPath` is still a path, forwarded into
`Vk::DiagnosticConfig::crashDumpPath`; an empty path is what the engine fills
in, and a path set by the caller is used as given.

Caches are regenerable by definition: a missing or foreign cache costs compile
time, never correctness -- `Vk::MatchesDevice` discards a store recorded on
another driver or device (the global pipeline key check in `PipelineBinaries.cpp`), and an
unwritable directory costs one log line.

`ZHLN_PROJECT_ROOT` (`Config.hpp`) stays a *compile-time source path*. It is only
used to recognize the tree a developer is running from; a distributed binary
fails that test on the receiving machine, because the executable is not under the
builder's `build/` directory, so it never consults a build tree that is not
there.
