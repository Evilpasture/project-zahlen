# zahlen

`zahlen` installs Zahlen engine packages into a per-user store and switches
between installed toolchains. For game project setup, see
[Consuming Zahlen](../../docs/CONSUMING.md).

## Quick start

```sh
zahlen init my-game                                      # scaffold zahlen.toml, src/main.cpp, and .gitignore
zahlen add gltf freecam                                  # update zahlen.toml, install closure, write zahlen.lock
zahlen run                                               # build into .zahlen/ and run the executable
zahlen dist                                              # bundle executable, engine libs, plugins, and assets to dist/
```

For toolchain-only management outside a project:

```sh
zahlen install                                           # Application + dependencies from the latest release
zahlen install application image --version <release-tag> # specific components from a pinned release
zahlen install application --from studio                 # components from a configured remote
zahlen sync --activate                                   # update to the latest release and switch to it
```

The first successful install activates its toolchain. Later installs leave the
active toolchain alone unless you pass `--activate` to `sync` or run
`zahlen use <id>`.

`zahlen --version` prints the manager's own date-based version (`YYYY.MM.DD`).
`zahlen list` and `zahlen info` show the installed engine toolchain versions.

## Commands

Run `zahlen --help` or `zahlen <command> --help` for usage. Unknown options and
missing values exit with an error. `-q` / `--quiet` is accepted by all commands
and suppresses per-file progress output.

### Projects

When `zahlen.toml` exists in the current directory or a parent directory,
project commands manage dependencies, builds, and bundles against the shared
store without copying toolchains into the project directory.

| Command | Effect |
| --- | --- |
| `zahlen init [--plugin] [name]` | Scaffold `zahlen.toml`, `src/main.cpp` (or `src/plugin.cpp` with `--plugin`), and `.gitignore` entries. Pass `--force` to overwrite. |
| `zahlen add <pkg>...` | Add dependencies to `zahlen.toml`, install missing packages into the shared store, and write `zahlen.lock`. |
| `zahlen remove <pkg>...` | Remove dependencies from `zahlen.toml` and update `zahlen.lock`. An argument matching an installed toolchain ID still removes that toolchain. |
| `zahlen lock` | Resolve `zahlen.toml` against the store or remote and write `zahlen.lock`. |
| `zahlen sync` | Reconcile the store with `zahlen.toml` and update `zahlen.lock` when inside a project (without global flags such as `--activate` or `--dry-run`). |
| `zahlen build [options] [-- <cmake-args>...]` | Generate `.zahlen/generated/CMakeLists.txt` (unless a root `CMakeLists.txt` exists), configure, build, and link `compile_commands.json` into the project root. |
| `zahlen run [options] [-- <app-args>...]` | Build (unless `--no-build` is passed) and run the compiled executable. |
| `zahlen dist [--out <dir>] [options] [-- <cmake-args>...]` | Build and install the executable, `libzahlen_engine.so`, locked plugins and manifests, and declared `assets` into `dist/` (or `<dir>`) with `$ORIGIN/lib` runtime lookup. |
| `zahlen clean` | Remove the `.zahlen/` cache and build directory. |

**Project build, run, and dist options:**

| Option | Effect |
| --- | --- |
| `--release` / `--debug` | Override `[build].type` from `zahlen.toml`. |
| `--offline` | Fail instead of contacting a remote when packages are missing from the store. |
| `--from <remote>` | Override `[build].remote` when resolving missing packages. |
| `--clean` | Remove the build directory for the selected configuration before configuring. |
| `--no-build` | (`run`) Launch the existing compiled binary without running CMake first. |
| `--out <dir>` | (`dist`) Write the bundle to `<dir>` instead of `dist/`. |
| `--force` | (`init`) Overwrite existing scaffold files. |
| `--plugin` | (`init`) Scaffold a dynamically loadable `COM::IAppLayer` plugin (`[build].kind = "plugin"`). |

`zahlen.toml` uses `[project]` (`name`, `version`, `engine`), `[build]`
(`kind`, `sources`, `include_dirs`, `assets`, `cmake`, `type`, `remote`),
`[dependencies]` (map of package or component names to version requirements),
and optional `[plugin]` metadata (`name`, `api`, `description`, `requires`,
`optional_requires`, `auto_load`, `hot_reload`) when `[build].kind = "plugin"`.
`zahlen.lock` records the resolved toolchain ID, profile, ABI hash, and sorted
package closure with SHA-256 digests. Commit both files.

For `[build].kind = "plugin"`, `zahlen build` generates
`zahlen_plugin_<name>.manifest.toml` beside the built shared library and
isolates symbols with `C/CXX_VISIBILITY_PRESET hidden`,
`VISIBILITY_INLINES_HIDDEN ON`, `ZHLN_EXPORT`, and `--exclude-libs,ALL` (no
linker version script). `zahlen dist` installs the plugin shared library, its
companion manifest, and declared `assets` without duplicating
`libzahlen_engine`. `zahlen run` refuses plugin projects.

To add third-party CMake dependencies without replacing the generated build,
place a `zahlen.cmake` file in the project root (or set `[build].cmake` to a
custom path). `zahlen` includes that file after linking `Zahlen::*` targets and
before `install()`, with `ZAHLEN_TARGET`, `ZAHLEN_PROJECT_ROOT`, and
`ZAHLEN_PREFIX` set. Editing the hook invalidates the configure cache
automatically.

If a `CMakeLists.txt` exists in the project root, `zahlen build` and `zahlen dist`
configure that file instead of generating `.zahlen/generated/CMakeLists.txt`
(and ignore `zahlen.cmake`).
`build` and `dist` honor `CMAKE_BUILD_PARALLEL_LEVEL` and forward arguments
after `--` to CMake configure (for example,
`zahlen build -- -DCMAKE_PREFIX_PATH=/opt/sysdeps`). Passing
`-DCMAKE_TOOLCHAIN_FILE=...` or `--toolchain=...` replaces the default Zahlen
toolchain file while keeping the active store prefix in `CMAKE_PREFIX_PATH`.

Use `zahlen toolchain <subcommand>` (`list`, `info`, `use`, `prefix`, `env`,
`install`, `sync`, `remove`, `which`, `shims`, `verify`) whenever you want to
target the global store explicitly from inside a project directory.

### Installing and updating

| Command | Effect |
| --- | --- |
| `zahlen install [component ...]` | Install signed components from `official` (default: `application` from `latest`). |
| `zahlen install <path\|dir>...` | Verify and install local archives or directories. |
| `zahlen install <remote>` | Install every package from a configured remote. |
| `zahlen install <remote>:<name>` | Install one package and its required dependencies from a remote. |
| `zahlen sync` | Install the active toolchain's package set from a newer release into a new directory. |

**`install` options:**

| Option | Effect |
| --- | --- |
| `--version <tag>` | Select an official release tag instead of `latest`. Rejects paths and custom `--from` remotes. |
| `--from <remote>` | Install component names from a configured remote instead of `official`. |
| `--only <a,b,...>` | Install only the named packages or components and their dependencies. Cannot be combined with `remote:<name>` or positional component names. |
| `--toolchain <id>` | Select which toolchain to install when a remote publishes more than one. |
| `--require-checksums` | Fail unless `SHA256SUMS` covers every archive. |
| `-s`, `--require-signatures` | Fail unless a trusted key signs the checksums. |
| `--ignore-missing` | Continue when a required dependency is absent and print a notice (for staged installs). |
| `--force` | Overwrite an existing package or allow running elevated when `ZHLN_ROOT` is set. |
| `-q`, `--quiet` | Suppress per-file progress output. |

**`sync` options:**

| Option | Effect |
| --- | --- |
| `--version <tag>` | Sync to a pinned official release tag instead of `latest`. Cannot be combined with `--from`. |
| `--from <remote>` | Sync from a configured remote instead of `official`. |
| `--activate` | Switch the active toolchain to the newly installed one after success. |
| `--dry-run` | Print the package set and target without downloading anything. |
| `--force` | Overwrite an existing toolchain payload if already present. |
| `-q`, `--quiet` | Suppress per-file progress output. |

**How names resolve:**

* Local archive files and directories containing `zahlen-*.tar.*`,
  `index.json`, or `SHA256SUMS` take precedence over bare component names.
  Unrelated project directories such as `./assets` do not shadow components.
  Use `./name` to force a local path, or `--from official` to force release
  component lookup. `official` is a built-in GitHub Releases source rather
  than a configured remote.
* `<name>` in `<remote>:<name>` or `--only` accepts a package name
  (`zahlen-gltf`), a component (`GLTF`), or an exported CMake target
  (`Zahlen::GLTF`). An unknown name fails and lists what the remote publishes.
* Dependencies are resolved and installed first. Format-2 remote indexes
  (written by `zahlen index`) list dependencies up front so `zahlen` downloads only
  the needed closure. Format-1 indexes omit them, so `zahlen` reads `requires[]`
  from `usr/share/zahlen/manifests/<package>.json` inside fetched archives.
  Archives remain the authority when both are present.
* Official installs and `--from` component installs always verify archive hashes
  and require a trusted signature over the index. Local path and bare remote
  installs check checksums and signatures only when requested with
  `--require-checksums` or `--require-signatures`.

```text
$ zahlen install upstream:zahlen-gltf
  closure    4 of 16: zahlen-engine zahlen-uischema zahlen-serialization zahlen-gltf
```

`sync` does not update toolchains in place. It installs the active toolchain's
packages and their dependency closure into a new toolchain directory. Without
`--activate`, it prints the `zahlen use <id>` command and leaves `ACTIVE` alone.
With `--activate`, it switches `ACTIVE` and reminds you that already-linked
binaries keep using the toolchain they were built against.

### Managing toolchains

| Command | Effect |
| --- | --- |
| `zahlen list [--files] [--json]` | List installed toolchains (active marked with `*`). |
| `zahlen info <id>` | Show compiler, profile, ABI, packages, and requirements. |
| `zahlen use <id>` | Set the active toolchain for future builds. |
| `zahlen prefix [id]` | Print the CMake prefix path (defaults to the active toolchain). |
| `zahlen env [id] [--shell posix\|cmd\|powershell]` | Print environment exports for building and running. |
| `zahlen which <tool>` | Print the path to an installed engine tool. |
| `zahlen remove <id> [--force]` | Delete a toolchain (`--force` is required to remove the active toolchain). |
| `zahlen remove --package <name>` | Delete one package using its recorded file list. |
| `zahlen shims enable\|disable` | Manage `~/.local/bin` (or `ZHLN_BIN_DIR`) shims that follow the active toolchain (POSIX only). |

### Verification, remotes, and keys

| Command | Effect |
| --- | --- |
| `zahlen verify <path\|dir\|remote>` | Run install verification checks without modifying the store. Accepts `--only`, `--toolchain`, `--require-checksums`, and `-s`/`--require-signatures`. |
| `zahlen index <dir> [--out <file>]` | Generate `index.json` describing the archives in `<dir>`. |
| `zahlen key add <file> [--name <n>]` | Trust a publisher's ed25519 public key. |
| `zahlen key list` | List trusted publisher keys. |
| `zahlen key remove <fingerprint>` | Remove a trusted key. |
| `zahlen remote add <name> <url>` | Register a local path, `file://`, or `https://` remote. |
| `zahlen remote list` | List configured remotes. |
| `zahlen remote remove <name>` | Remove a configured remote. |

The official release signing key at
[`packaging/keys/zahlen-release.pub`](../../packaging/keys/zahlen-release.pub) is
embedded in `zahlen` at build time. Planned key rotations ship dual-signed
transition releases so stores trusting either key can verify the upgrade. See
[Upgrading](../../docs/UPGRADING.md).

## Store layout

`ZHLN_ROOT` defaults to `${XDG_DATA_HOME:-~/.local/share}/zahlen` on POSIX and
`%LOCALAPPDATA%\zahlen` on Windows. `ZHLN_BIN_DIR` defaults to `$HOME/.local/bin`
on POSIX and `%LOCALAPPDATA%\zahlen\bin` on Windows.

```text
$ZHLN_ROOT/
├── store/<toolchain-id>/usr/{bin,lib,include,share}   # immutable payload
├── store/<toolchain-id>/zahlen/                         # install records
├── store/ACTIVE                                       # active toolchain id
├── active -> store/<toolchain-id>                     # POSIX symlink mirroring ACTIVE
├── keys/<fingerprint>.key                             # trusted publisher keys
├── remotes/<name>                                     # remote definitions
└── cache/<sha256>                                     # downloaded archives
```

Store behavior:

* **Relocatable.** No file inside the store records an absolute path, and the
  POSIX `active` symlink is relative.
* **Privilege guard.** `zahlen` refuses to run elevated unless `ZHLN_ROOT` is set
  explicitly (except `zahlen index`, which does not open a store). System roots
  such as `/usr`, `/opt`, `/etc`, and `%ProgramFiles%` are always rejected.
* **Archive safety.** Payload paths must stay under `usr/`. Absolute paths,
  `..`, backslashes, drive letters, colons, control characters, device nodes,
  duplicate files, and symlinks acting as path prefixes for other members are
  rejected before anything is written to the store.
* **Immutable selection.** `zahlen use` updates `ACTIVE` for subsequent lookups
  and does not rewrite existing binaries or their runtime search paths.

### Windows differences

* `shims` is not supported on Windows. Use `zahlen env --shell powershell` (or
  `cmd`) to put the active toolchain on `PATH`.
* Archives containing symlinks require Developer Mode or elevation. Hard links
  fall back to file copies.
* POSIX file modes (`0755`, etc.) are ignored because Windows determines
  executability from file extensions. Installed files remain replaceable.
* Paths longer than `MAX_PATH` are supported using extended-length paths.

## Signing

`SHA256SUMS.ed25519` and `index.json.ed25519` contain one signer line per key:

```text
<fingerprint-hex> <base64 ed25519 signature>
```

Each signature covers the exact bytes of the file named before the extension.
Multiple signer lines are allowed, and a signature from any trusted key is
accepted. The project key is documented in
[`packaging/keys/README.md`](../../packaging/keys/README.md).

`zahlen` verifies signatures but does not create them. Release jobs sign using
OpenSSL:

```sh
openssl genpkey -algorithm ed25519 -out release-key.pem
openssl pkey -in release-key.pem -pubout -outform DER | tail -c 32 | base64 > key.pub
openssl pkeyutl -sign -inkey release-key.pem -rawin -in SHA256SUMS -out sig.bin
printf '%s ' "$(fingerprint)" && base64 sig.bin
```

For publishing metadata, see
[package metadata](../../packaging/README.md#publishing-metadata).

## Building

`utils/zahlen` is a standalone C++23 project with no link dependency on the
engine. GCC builds link `libstdc++` statically.

### Build and test

```sh
cmake -S utils/zahlen -B build-zahlen -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-zahlen
ctest --test-dir build-zahlen --output-on-failure
```

| Dependency | Used for | If missing |
| --- | --- | --- |
| simdjson | Parsing `toolchain.json`, manifests, and remote indexes | Build error. Pass `-DZAHLEN_CLI_SIMDJSON_DIR=` or init `extern/simdjson`. |
| toml++ | Parsing `zahlen.toml` and `zahlen.lock` (header-only, exceptions disabled) | Falls back to pinned `FetchContent` (see `utils/zahlen/CMakeLists.txt`). Override with `-DZAHLEN_CLI_TOMLPLUSPLUS_INCLUDE_DIR=`. |
| zlib | `.tar.gz` archives | Build error. |
| zstd | `.tar.zst` archives | `.tar.zst` rejected (`.tar.gz` still works). |
| OpenSSL | ed25519 signature verification | Built without `--require-signatures`. |
| libcurl | `https://` remotes | Only `file://` and local paths work. |

The test suite lives in `utils/zahlen/tests/main.cpp` and runs via `ctest`.
Signature tests are skipped when OpenSSL is not present.

### Code conventions

* Exceptions and RTTI are disabled. Fallible operations return
  `std::expected<T, Fail>` (`struct Fail { std::string message; int code = 1; };`),
  and resources are created through factory methods (`InputFile::Open`,
  `StoreLock::Acquire`, `Archive::Open`). Propagate errors with
  `std::unexpected`, use `and_then` for dependent steps, and use early returns
  for validation loops.
* Naming uses PascalCase for functions and types, camelCase for variables, `m_`
  for private members, and no `k` prefix on constants. Preserve external API
  spellings.
* Apply formatting and lint checks with `utils/zahlen/.clang-tidy`:

```sh
cmake -S utils/zahlen -B build/zahlen -G Ninja -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
clang-tidy -p build/zahlen --fix --fix-notes src/*.cpp tests/main.cpp
```
