# Upgrading Zahlen

The package manager and the engine release are versioned separately:

| Component | Version format | Check with |
| --- | --- | --- |
| `zahlen` (manager) | Date-based (`YYYY.MM.DD`) | `zahlen --version` |
| Engine toolchain | Release tag (`v<major>.<minor>.<patch>`) and toolchain ID (`<version>-<compiler>-<arch>-<profile>`) | `zahlen list` |

Updating the `zahlen` system package (for example on Arch Linux) updates only the
manager. Your installed toolchains under `$ZHLN_ROOT/store/` are not modified,
so upgrading the engine is always an explicit step.

## Upgrade to the latest release

```sh
zahlen sync --activate
# Inside a zahlen.toml project, bare `zahlen sync` reconciles zahlen.lock.
# Pass --activate (or use `zahlen toolchain sync`) to target the global store.
```

`zahlen sync` reads the packages currently installed in your active toolchain,
downloads that same set (plus any new dependencies) from the latest release into
a new directory, and switches the active toolchain when `--activate` is passed.
Existing toolchains are never overwritten. If the new release omits or renames
an installed package, `sync` fails and leaves the active toolchain intact.

Without `--activate`, `sync` installs the new toolchain and prints the
`zahlen use <id>` command so you can inspect or switch later.

| Flag | Effect |
| --- | --- |
| `--version <tag>` | Sync to a specific release tag instead of `latest`. |
| `--from <remote>` | Sync from a configured remote instead of `official`. |
| `--activate` | Switch the active toolchain after a successful install. |
| `--dry-run` | Print the package set and target without downloading anything. |
| `--force` | Overwrite an existing toolchain payload if already present. |

## Migrating a plugin to the COM capability ABI

Plugins are built against the engine's COM interfaces. When a release changes
those interfaces, a plugin built for the older ABI must be rebuilt. The
sections below describe what a plugin author writes.

### Plugin entry point

A plugin exports one function and one seal specialization, both naming
`ZHLN::COM::CreatePlugin`:

```cpp
#include <Zahlen/COM/ICapabilityHost.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/COM/IPlugin.hpp>
#include <Zahlen/Common.h>

namespace {

class MyPlugin final : public ZHLN::COM::Implements<MyPlugin, ZHLN::IPlugin> {
  public:
    auto OnStart(ZHLN::ICapabilityHost* host) noexcept -> ZHLN::COM::Result<void> override;
    void OnStop(ZHLN::ICapabilityHost* host) noexcept override;
};

} // namespace

namespace ZHLN::COM {

ZHLN_EXPORT auto CreatePlugin(const ChainInNode* config, ILogger* logger) noexcept -> Result<IPlugin*> {
    if (config != nullptr) {
        ReportPluginConfigError(logger, "my_plugin", Error::UnsupportedExtension);
        return Error::UnsupportedExtension;
    }
    auto* instance = new (std::nothrow) MyPlugin();
    if (instance == nullptr) {
        return Error::AllocationFailed;
    }
    return static_cast<IPlugin*>(instance);
}

} // namespace ZHLN::COM

template <>
ZHLN_EXPORT void ZHLN::COM::EntryPointWitness<&ZHLN::COM::CreatePlugin>::Seal() noexcept {}
```

The seal is an explicit template specialization of `EntryPointWitness`, and it
is compiled into the plugin. A host resolves it by its mangled name before
calling `CreatePlugin`, so a plugin built against a different declaration of
the entry point is refused at load time rather than crashing later.

### Lifecycle and frame callbacks

`IPlugin` has `OnStart` and `OnStop`. The three frame callbacks live in separate
optional interfaces that a plugin adds to its own base list:

```cpp
class MyPlugin final
    : public ZHLN::COM::Implements<MyPlugin,
                                   ZHLN::IPlugin,
                                   ZHLN::IPluginTick,
                                   ZHLN::IPluginBeforeRender,
                                   ZHLN::IPluginAfterTick> {
  public:
    auto OnStart(ZHLN::ICapabilityHost* host) noexcept -> ZHLN::COM::Result<void> override;
    auto OnTick(ZHLN::ICapabilityHost* host, float dt) noexcept -> ZHLN::COM::Result<void> override;
    auto OnBeforeRender(ZHLN::ICapabilityHost* host, float dt) noexcept -> ZHLN::COM::Result<void> override;
    auto OnAfterTick(ZHLN::ICapabilityHost* host, float dt) noexcept -> ZHLN::COM::Result<void> override;
    void OnStop(ZHLN::ICapabilityHost* host) noexcept override;
};
```

A plugin lists only the interfaces it implements. The host asks for each one
once, when the plugin is loaded, and a plugin that omits `IPluginTick` is never
called per frame, so an interface whose callback would do nothing is better left
out of the base list. `OnStart` returning an error means `OnStop` does not
follow.

### Reaching the host

`OnStart` and `OnStop` receive an `ICapabilityHost`. Call `Borrow<T>()` on it for
the capability you need, and check for null, because a logic-world host lends
neither a graphics device, a window, nor audio:

```cpp
auto MyPlugin::OnStart(ZHLN::ICapabilityHost* host) noexcept -> ZHLN::COM::Result<void> {
    auto* entities = host->Borrow<ZHLN::IEntities>();
    if (entities == nullptr) {
        return ZHLN::COM::Error::UnsupportedExtension;
    }
    return ZHLN::COM::Success;
}
```

Inside an engine every core subsystem is lent, and one that did not start
reports that itself, as `IAudioPost::Initialized()` does.

Include the header of every interface you borrow, because `Borrow<T>()` needs a
complete type. Because `IPlugin` is handed an `ICapabilityHost` rather than an
`IEngine`, the same plugin runs inside the full engine and inside a headless
`ILogicWorld`.

UI geometry goes through `IGraphicsDevice::SubmitUI`, which takes a
`UISubmitInfo` from `<Zahlen/COM/UISubmit.hpp>` and copies it during the call.
`IWindowHost` carries window lifecycle, cursor and mouse capture, and host input.

### Plugins that never leave your binary

A plugin does not have to be a shared library. Register a `COM::Ref<IPlugin>`
directly and the host drives it identically:

```cpp
app.AddPlugin(ZHLN::COM::Ref<ZHLN::IPlugin>::Adopt(new MyPlugin()));
```

### Plugin manifests

The `[plugin]` table of a `*.manifest.toml` is unchanged by this migration.
Its `api` key is the manifest schema version, and a host refuses a manifest
whose `api` it does not understand. The compiled ABI of the plugin is checked
separately: a host resolves the `EntryPointWitness` seal and the `CreatePlugin`
entry point by their mangled names before calling either, so a plugin built
against a different declaration is refused at load time.

### Exported engine symbols

The engine exports `ZHLN::COM::CreateEngine`, `ZHLN::COM::CreateLogicWorld`,
`ZHLN::COM::CreateLogger` and `ZHLN::COM::RenderGraphDump`, each under a symbol
version node. `CreateEngine` and `CreateLogicWorld` take a configuration chain
and a logger, and return `Result<T*>` with no default arguments:

```cpp
const ZHLN::COM::Result<ZHLN::IEngine*> created =
    ZHLN::COM::CreateEngine(chain.Head(), logger.Get());
if (!created.HasValue()) {
    return created.Error();
}
auto engine = ZHLN::COM::Ref<ZHLN::IEngine>::Adopt(created.Value());
```

The `ZHLN::` spellings (`ZHLN::CreateEngine`, `ZHLN::CreateLogicWorld`,
`ZHLN::CreateLogger`) return an owning `std::expected` instead, and are what
application code usually calls.

Interface identity is carried by `InterfaceID`, which pairs an interface's
canonical name with `InterfaceSignatureHash`. A changed virtual table produces
a different `InterfaceID`, so a host and a plugin that disagree about an
interface fail to find each other through `Borrow` and `QueryInterface`.

## Rebuild your game

Switching the active toolchain affects future builds only. Already-compiled
binaries keep using the toolchain they were linked against.

For a `zahlen.toml` project, update `[project].engine` if it pins a version,
refresh `zahlen.lock`, and rebuild:

```sh
zahlen lock
zahlen build
```

For a standalone `CMakeLists.txt` build, reconfigure and rebuild with the new
toolchain file:

```sh
cmake -S my-game -B build --toolchain="$(zahlen prefix)/share/zahlen/ZahlenToolchain.cmake"
cmake --build build
```

## Remove old toolchains

Once your game builds and runs on the new version, remove older toolchains with:

```sh
zahlen remove <old-toolchain-id>
```

## Pinning a release manually

Instead of `sync`, you can install and activate a pinned release directly:

```sh
zahlen install official --version <release-tag>   # all packages in the release
# or:
zahlen install --version <release-tag>            # Application and its dependencies
zahlen use <toolchain-id>
```

For fresh setup and project configuration, see
[Consuming Zahlen](CONSUMING.md).
