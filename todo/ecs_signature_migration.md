# Signature-driven ECS migration (`refactor-ecs`)

## Goal

Use `AddSystem<&Fn>(ISystemScheduler&, System::Stage, Placement, anchor)` for
**genuine per-entity / per-component data transforms**: systems whose work is
exactly the component accesses and event accesses their signatures declare.
For those systems, a host layer's `Start` registers the systems and `Stop`
resets the `ScopedSystem` guards while its code is still mapped.

`AddSystem` is not a universal replacement for `IAppLayer`. Stateful host
services — GPU resource owners, network/session state machines, internally
parallel subsystem contexts, and dynamic string-keyed entity orchestration —
remain `IAppLayer` (`Start` / `Tick` / `BeforeRender` / `AfterTick` / `Stop`).
That follows `include/ARCHITECTURE.md` §1.1: ECS owns scene state (things there
are many of, keyed by entity); subsystems own their own state (things there is
exactly one of).

A scheduled system must not use `Res<IEntities>` (or another undeclared
capability) to perform work the scheduler cannot see in `System::Spec::accesses`
/ `eventAccesses` / `usesCommandBuffer`. Structural or dynamic work belongs in
`Commands`, in declared event channels drained by the host, or in an `IAppLayer`
phase running outside the parallel graph. Cold-start seeding, scene
deserialization and replay/test adapters over `IEntities` are still legitimate
— they are not scheduled frame systems.

## The pattern in the commit history

`refactor-ecs` converts **one subsystem at a time**, with a test/doc pass after
it, so a behaviour regression cannot be mistaken for a migration mistake:

| commit | what it did |
| :--- | :--- |
| `31740912` | moved resources and frame state out of the old `SystemParameters` carrier into components / `PrimaryCamera`, preparing the public signature types |
| `cfe04965` | deleted `toolkit/Toolkit/ECS/Query.hpp` + `SceneSpawn.hpp`, installed `include/Zahlen/ECS/{Query,ScopedSystem,Systems}.hpp`, and migrated the FreeCam plugin plus samples/tests to the new API |
| `bcd8863b` | `Character::Layer` -> `AddSystem<&DriveCharacters>` + `AddSystem<&PushPropsSystem>` (`Query`, `ActionReader`, `Res<ISimulation>`, `FrameDt`), "no per-frame `IEntities` Step path" documented |
| `bf882402` | `CameraRig::Layer` -> `AddSystem<&UpdateSystem>` placed `Before "CameraSystem"`; `BeforeRender` reduced to re-seeding |
| `4efabafd`, `ebf088fc` | test/fixture fallout |

Each converted layer keeps its authoring helpers (`Attach`, `Detach`, `Seed`) and
replaces the `IEntities` loop with a free function whose parameters are
`Query<...>`, `Commands`, `EventReader/Writer<E>`, `ActionReader`, `AudioPost`,
`Res<T>` / `Optional<Res<T>>`, `Local<T>`, `FrameDt` / `FrameAlpha` /
`FrameIndex` or `const ILogger*`. `ScopedSystem` owns registration; `ScopedService`
owns any capability the `Res<T>` parameters need.

## Status after this patch

| area | per-frame path before | status | remaining blocker |
| :--- | :--- | :--- | :--- |
| `extensions/FreeCam` | `Step(IEngine&, dt)` + `Apply(IEntities&,...)` | **done**: legacy path deleted; hosts register `UpdateSystem` | — |
| `extensions/CharacterController` | `Step(IEngine&, dt)` | done (`bcd8863b`) | — |
| `extensions/Camera` | `Step(IEngine&, dt)` | done (`bf882402`) | — |
| `gameplay/Interaction` (door/button movement) | `DoorMovementSystem::Update(IEntities&, dt, ...)` | **done**: `AdvanceDoors` / `AdvanceButtons` mutate only declared components and publish `EntityOutputEvent` via `EventWriter` | dynamic dispatch and kinematic pose sync run in `Layer::Tick` outside the graph |
| `gameplay/Interaction` (trigger/pickup/teleport I/O) | `InteractionSystem::Update(IEntities&, ...)` | **keep host-driven** (`todo/com_only_refactor.md` 3.2) | Source-style string-keyed dispatch is dynamic/structural and runs single-threaded in `Layer::Tick`, not in the parallel graph |
| `extensions/net/Network` (interpolation) | `Step(IEngine&, dt)` | **done**: `InterpolateReplicated(Query<...>, FrameDt)` + `Net::Layer::Start` | — |
| `extensions/net/Network` (socket decode) | `Client::PollEvents` | cold-start / host I/O, not an ECS system | — |
| `extensions/Animation` (`AnimationSystem`, `ProceduralAnimation`) | `Step(IEngine&, Context&, dt)` | **keep as host layer** | `Animation::Context` is a subsystem-owned, internally parallel context; revisit only through a designed `IAnimationService`, never `Res<IEntities>` |
| `extensions/VFX` (`Explosion`, `Lightning`, `CombatFX`) | `BeforeRender(IEngine&, dt)` | **keep as `IAppLayer` + `IVfxLayer`** | per-effect particle pools, GPU `ResourceScope`s, device-generation tracking and lifecycle hooks live in `System::Impl` |
| `extensions/Terrain`, `extensions/Screenshot` | `BeforeRender` / `AfterTick` | not ECS loops; host resource services | out of scope, keep as host layers |
| `plugins/Lua` (`Layer::Tick` / `BeforeRender`) | file-watch / console state evaluation | not an ECS loop; Lua is a state/config engine | out of scope (`todo/lua_state_management_roadmap.md`) |
| `app/ProjectLight/ProjectLightClient` | `Layer::Tick` / `BeforeRender` | **keep as application layer** | wire-side `ReplicatedObject` is still a second scene record; see `todo/ecs_system_of_record.md` |
| `gameplay/ALife/Simulator` | `Simulator::Update(IEntities&, dt, ...)` | **keep as standalone subsystem** | owns `SpatialGrid`, level graph and faction state; optimize entity access with `Query::From`, do not schedule it |
| `extensions/Benchmark`, `utils/editor`, `utils/scene/TerrainDiagnostic` | host/tick callbacks | tooling, not ECS systems | out of scope |
| `extensions/Camera::Layer::BeforeRender` | re-seeds a changed main camera | intentional cold-start hook, not a frame loop | — |
| `tests/**`, `samples/**` | direct `Step`/`Apply` calls | FreeCam + Interaction callers migrated; `Animation::Step` replay calls intentionally kept | host-layer calls are intentional, not migration debt |

`src/engine/system/*` and `src/ecs/SystemGraph` are a **separate tier**: they are
already signature-driven through the internal `ECS::Query` / `Res<T>` /
`ResMut<T>` / `Local<T>` resolvers. They are compiled into the engine's graphs by
`SystemWiring.cpp` and do not use the COM scheduler. This roadmap is about the
consumer side of the boundary.

## Next plan

1. **Interaction.** The split is complete. Scheduled movement systems publish
   `EntityOutputEvent`; `Layer::Tick` drains committed events, runs
   `InteractionSystem::Update` (`FireEntityInput` / `FireEntityOutputs` /
   `TeleportPlayer`), and synchronizes kinematic poses on the host thread.
   No further migration is planned unless same-frame output latency becomes a
   design requirement; if it does, solve it explicitly rather than putting
   `IEntities` back into a scheduled signature.
2. **Animation / ProceduralAnimation.** Keep `Animation::Layer` /
   `ProceduralAnimation::Layer` host-driven. Only revisit if a concrete ordering
   requirement appears between two graph nodes; then design a standalone
   `IAnimationService` COM interface first (as `ISceneResourceCache` was
   designed), instead of tunnelling `IEntities` through `Res`.
3. **VFX.** Keep `Explosion` / `Lightning` / `CombatFX` as `IAppLayer` +
   `IVfxLayer`. They are host resource services in the same category as
   `Terrain` and `Screenshot`, not component transform loops.
4. **ProjectLight.** Keep `ClientSession` + `SceneMirror` as an application
   layer. Any future work belongs to `todo/ecs_system_of_record.md` (dissolving
   the wire record into components), not to scheduler registration.
5. **ALife.** Keep `Simulator` standalone and internally parallel. The clean
   optimization is to replace `EntitiesWith<ALifeComponent>()` + per-entity
   `Get<ALifeComponent>` in `Simulator::Update` with dense spans obtained from
   `Query<ALifeComponent&>::From(entities)`, preserving `TaskSystem::ParallelFor`
   batching and `Simulator`'s ownership of its grid/graph/faction state.
6. **Seal the scheduler boundary.** Add a configure-time check that no
   `AddSystem<&Fn>` target declares `Res<IEntities>` and that gameplay layers do
   not register core engine interfaces (`IEntities`, `ISimulation`,
   `IAudioDevice`) into `IServiceRegistry` merely to satisfy a signature.

## Acceptance

* `rg 'Step\\(IEngine|BeforeRender\\(IEngine' extensions gameplay app plugins`
  finds only the staged entries above, each with a roadmap row.
* Every registered system is held by a `ScopedSystem` reset in `Stop`/`OnStop`.
* No registered system declares `Res<IEntities>`; no gameplay layer registers
  a core engine interface into `IServiceRegistry` to satisfy a signature.
* Stateful host services are documented as `IAppLayer` responsibilities rather
  than forced into `AddSystem`.
* `ZHLN_GOVERNANCE_CACHE=0 python3 configure/run_governance_checks.py --no-cache`
  passes, and the extras/render `ztest` suites stay green after each stage.
