# COM Console and scripting inspection

Find and link `Zahlen::Scripting` and `Zahlen::Console`. Neither target links
Lua. Lua scripting ships separately in `zahlen_plugin_lua` (which requires a
system LuaJIT library).

`ConsoleDebugger` accepts `IEngine`, `IEntities`, or a host-owned
`ScriptComponentAccess`. `ScriptECSBridge` accepts `IEntities` or that same
access table. Release bridges and retained boxes before retiring your host
`ProcessScope` task scheduler. Run property reads and writes between frames with
no overlapping graph or structural ECS mutations.

## Component inspection

Host reflection tables map bare property and type names to canonical COM
component names. Core component bindings are active when `IEntities` publishes
their POD ABI. You can also register your own POD component manifest on the
host, which declares metadata without attaching components or allocating storage
(attach data through `IEntities` as usual).

Non-POD types (such as `std::string` or `std::vector` owners, or opaque runtime
state) cannot be registered as COM components. Keep them engine-owned or
host-owned. `ScriptBinder` reflects host-owned STL values locally, and the
`types` and `type` commands can inspect a reflected type's metadata without
granting storage access.

`Get`, `Attach`, `Detach`, and `ListEntitiesWith` all take canonical component
names. Unpublished engine components and short-name aliases are rejected.
Published POD engine components route to typed storage with exact size,
alignment, and `LayoutHash` checks, while consumer-defined dynamic components
use raw byte storage. `ILogicWorld` also publishes the data-only `PBR` component
so debugger commands can run without graphics, audio, or a window.

`ComponentPolicy` marks components that own external physics, audio, or GPU
handles. You can inspect those components, while reflective writes (`set`,
element writes, and nested mutations) are rejected. Update resource-owning
components through their owning COM capability's lifecycle methods instead.

## Commands and host CLI

Supported console commands are `help` / `?`, `types`, `type`, `entity` /
`inspect`, `get`, `set`, `patch`, `sym` / `addr`, and `find`. Numeric entity and
address tokens must parse completely with no trailing characters. `patch` is
currently unsupported in `Console` and reports that Lua patching is unavailable
(Lua scripting lives separately in `zahlen_plugin_lua`).

`zahlen-scene-host` accepts repeatable startup commands:

```sh
zahlen-scene-host --headless --frames 3 --raster-only \
  --console-command 'find FallbackGround' \
  --console-command 'type PBRComponent'
```

Commands execute once after scene creation during startup. Output is stored in
the host's `GameConsole` history (for optional UI display via `HostUI`) and
written to host logs. Passing `--console-command` when `Console` is not built in
returns an error.

## Boxed values, arrays, and lifetime

Entity-rooted boxes store their component name, property name, and full path
(including nested struct fields, indexed struct arrays, and nested arrays). They
hold a host-side lifetime token to their originating capability owner and never
cache raw ECS addresses.

- Every `get` and `set` re-validates entity generation, component membership,
  and each path index. Sparse-set growth or moves are safe.
- Removed components and dead entities return an error. Reattaching on the same
  live entity resolves the new component.
- Boxes are bound to their originating world, so an identical entity ID in
  another world is rejected.
- Array snapshots recursively stamp contained boxes, including nested arrays.
  Assignment resolves boxed right-hand values recursively before invoking typed
  setters, allowing struct arrays to be copied without stale pointers.
- Host-owned raw boxes borrow local host values, whose lifetimes you manage.
  `FixedString` fields convert to and from strings, and over-capacity
  assignments fail rather than truncating.

`ResolveBoxedPointer` returns a borrowed POD interior pointer for immediate
host-side reflection.

> [!WARNING]
> Do not retain the pointer returned by `ResolveBoxedPointer` across subsequent operations or ECS mutations, because later moves or reallocations invalidate it and cause undefined behavior.
