# Authoring Zahlen plugins

This guide explains how to build a Zahlen plugin: a shared library that a host
application loads at runtime to extend its behavior. Plugins implement the
`ZHLN::IPlugin` interface.

`zahlen run` refuses to start a plugin project because the host owns the engine
and the frame loop. Build the library and let a host application load it.

Use a plugin when you want to ship behavior that a host loads on demand or
reloads without restarting. Build an application instead when you control the
process entry point and the full frame loop.

## 1. Scaffold the project

Run the scaffolder from an empty directory:

```sh
zahlen init --plugin my-fx
```

`zahlen init --plugin` creates:

- `zahlen.toml` with `[build].kind = "plugin"`.
- `src/plugin.cpp`, a starting implementation of `IPlugin`.
- `.gitignore` entries for `.zahlen/`, `dist/`, and `compile_commands.json`.

The plugin id derives from the directory or from `[plugin].name`. It must use
lowercase ASCII letters, digits, `_`, `-`, or `.`. It must stay between 1 and 96
characters and avoid `-` or `.` as the first or last character.

The scaffolded `zahlen.toml` looks like this:

```toml
[project]
name = "my-fx"
engine = "*"

[build]
kind = "plugin"
sources = ["src/plugin.cpp"]

[plugin]
name = "my_fx"
api = 1

[dependencies]
engine = "*"
```

`[project].engine` pins the engine toolchain. The value `*` matches any
installed engine. Set a concrete toolchain id to lock the build.

## 2. Implement the plugin

Open `src/plugin.cpp`. The scaffold defines a `PluginLayer` class that inherits
`COM::Implements<PluginLayer, IPlugin>` and overrides the two lifecycle hooks:

- `OnStart` runs once when the host loads the plugin. Returning an error stops
  the load, and `OnStop` does not follow.
- `OnStop` runs when the host unloads the plugin.

Both receive an `ICapabilityHost*`. Call `host->Borrow<T>()` for the capability
you need, and include the header of every interface you borrow, because
`Borrow<T>()` needs a complete type. Check the result for null: a logic-world
host lends neither a graphics device, a window, nor audio. Inside an engine
every core subsystem is lent, and one that did not start reports that itself,
as `IAudioPost::Initialized()` does.

The three frame callbacks are separate optional interfaces. Add one to your
class's base list and implement it:

```cpp
class PluginLayer final
    : public ZHLN::COM::Implements<PluginLayer,
                                   ZHLN::IPlugin,
                                   ZHLN::IPluginTick> {
  public:
    auto OnStart(ZHLN::ICapabilityHost* host) noexcept -> ZHLN::COM::Result<void> override;
    auto OnTick(ZHLN::ICapabilityHost* host, float dt) noexcept -> ZHLN::COM::Result<void> override;
    void OnStop(ZHLN::ICapabilityHost* host) noexcept override;
};
```

- `IPluginTick::OnTick` runs every simulation step.
- `IPluginBeforeRender::OnBeforeRender` runs before the frame is drawn.
- `IPluginAfterTick::OnAfterTick` runs after the simulation step.

List only the interfaces you implement. The host asks a plugin which of them it
provides once, when it loads the plugin, and calls each one at its own point in
the frame. An interface your class does not list is never asked for and never
called, so a plugin that only registers a service pays no per-frame cost. Listing
an interface whose callback does nothing gives up that saving, because the host
has no way to tell an empty callback from a useful one.

Two declarations form the stable ABI boundary:

```cpp
namespace ZHLN::COM {

ZHLN_EXPORT auto CreatePlugin(const ChainInNode* config, ILogger* logger) noexcept -> Result<IPlugin*> {
    if (config != nullptr) {
        ReportPluginConfigError(logger, "my_fx", Error::UnsupportedExtension);
        return Error::UnsupportedExtension;
    }
    auto* instance = new (std::nothrow) PluginLayer();
    if (instance == nullptr) {
        return Error::AllocationFailed;
    }
    return static_cast<IPlugin*>(instance);
}

} // namespace ZHLN::COM

template <>
ZHLN_EXPORT void ZHLN::COM::EntryPointWitness<&ZHLN::COM::CreatePlugin>::Seal() noexcept {}
```

`CreatePlugin` allocates and returns your `IPlugin`. Report a configuration you
cannot use through `ReportPluginConfigError`, which writes to the logger the host
passed in, and then return the error. `EntryPointWitness<&CreatePlugin>::Seal()`
marks that function as the entry point the host looks up. Keep it even when your
class needs no extra setup.

See [Unified `ZHLN::App` and COM Plugin ABI](COMApp.md) and the `COM*` reference
docs for the full `IPlugin` contract and the available host capabilities.

## 3. Configure the plugin manifest

The `[plugin]` table in `zahlen.toml` controls metadata and load behavior:

| Field | Type | Default | Meaning |
| --- | --- | --- | --- |
| `name` | string | from `[project].name` | Unique plugin id (lowercase `[a-z0-9_.-]`). |
| `api` | integer | `1` | Manifest schema version. Only `1` is supported. The compiled plugin ABI is verified at load time through the entry point's seal symbol. |
| `description` | string | empty | Human-readable summary. |
| `requires` | string array | empty | Plugins this one needs to load. |
| `optional_requires` | string array | empty | Plugins loaded first when present. |
| `auto_load` | bool | `false` | Host loads the plugin on startup. |
| `hot_reload` | bool | `true` | Host may reload the library without restart. |

`zahlen` validates the manifest and reports errors before building:

- `api` must equal `1`.
- `[plugin]` requires `[build].kind = "plugin"`.
- A plugin name cannot appear in both `requires` and `optional_requires`.
- A dependency cannot name the plugin itself.
- Duplicate entries in `requires` or `optional_requires` are rejected.
- Unknown keys in `[plugin]` are rejected.

## 4. Build

Run the build to produce the shared library:

```sh
zahlen build
```

`zahlen build` generates a CMake project under `.zahlen/generated/` and compiles
`libzahlen_plugin_<name>.so` (or `zahlen_plugin_<name>.dll` on Windows). It also
writes a companion manifest, `zahlen_plugin_<name>.manifest.toml`, next to the
library.

The plugin exports only two symbols: `CreatePlugin` and its seal.
Compiler visibility attributes and `ZHLN_EXPORT` produce that isolation. The
generated `CMakeLists.txt` sets hidden visibility, `VISIBILITY_INLINES_HIDDEN
ON`, and `LINKER:--exclude-libs,ALL` on MinGW and non-Apple Unix. It contains no
`--version-script`, no `zahlen_plugin.map`, and no hardcoded mangled names. The
plugin does not re-export the engine, so the host supplies `libzahlen_engine`.

## 5. Run is unavailable

`zahlen run` exits with an error for plugin projects:

```
cannot run a plugin project directly; load the built library from a host application
```

Load the built `libzahlen_plugin_<name>.so` from a host application through its
plugin loader.

## Distribution

### Local bundle

`zahlen dist` installs the library, the companion manifest, and the directories
listed in `[build].assets` into a relocatable tree:

```sh
zahlen dist
```

The output places the plugin at the root of `dist/`:

```
dist/
  libzahlen_plugin_my_fx.so
  zahlen_plugin_my_fx.manifest.toml
  assets/
```

Copy both the library and the manifest into a host game's `lib/zahlen/plugins/`
directory, or ship them beside the game. The host loads plugins from that path.

### As a dependency of a host application

A host game declares the plugin in `[dependencies]`. When the host builds or
distributes, `zahlen` resolves the locked plugin and bundles it into
`lib/zahlen/plugins/`. Set `auto_load = true` so the host loads the plugin on
startup. Otherwise, the host loads it on demand.

> [!WARNING]
> A plugin listed in `requires` must be present and loadable, or the host fails
> to start. Use `optional_requires` for plugins that extend behavior only when
> available.

### Publish to a remote

To share a plugin beyond a single checkout, publish it through the same remote
machinery that distributes engine releases:

1. Build the plugin with `zahlen build`.
2. Lay out a distribution directory with the library, manifest, and assets.
3. Build a signed index over that directory with `zahlen index <dir>`.
4. Register the hosting location with `zahlen remote add <name> <url>`.
5. Consumers trust your signing key with `zahlen key add <key.pub> --name <who>`,
   add the plugin to `[dependencies]`, and run `zahlen sync`.

See [Consuming Zahlen as a game developer](CONSUMING.md) and the store and
remote references for the full release and trust flow.

## References

- [Unified `ZHLN::App` and COM Plugin ABI](COMApp.md)
- [Consuming Zahlen as a game developer](CONSUMING.md)
- [zahlen command reference](../utils/zahlen/README.md)
