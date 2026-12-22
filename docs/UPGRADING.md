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
