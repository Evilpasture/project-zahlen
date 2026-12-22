# zpkg

`zpkg` installs Zahlen engine packages into a per-user store and switches
between installed toolchains. For game project setup, see
[Consuming Zahlen](../../docs/CONSUMING.md).

## Quick start

```sh
zpkg init my-game                                      # scaffold zahlen.toml, src/main.cpp, and .gitignore
zpkg add gltf freecam                                  # update zahlen.toml, install closure, write zahlen.lock
zpkg run                                               # build into .zpkg/ and run the executable
zpkg dist                                              # bundle executable, engine libs, plugins, and assets to dist/
```

For toolchain-only management outside a project:

```sh
zpkg install                                           # Application + dependencies from the latest release
zpkg install application image --version <release-tag> # specific components from a pinned release
zpkg install application --from studio                 # components from a configured remote
zpkg sync --activate                                   # update to the latest release and switch to it
```

The first successful install activates its toolchain. Later installs leave the
active toolchain alone unless you pass `--activate` to `sync` or run
`zpkg use <id>`.

`zpkg --version` prints the manager's own date-based version (`YYYY.MM.DD`).
`zpkg list` and `zpkg info` show the installed engine toolchain versions.

## Commands

Run `zpkg --help` or `zpkg <command> --help` for usage. Unknown options and
missing values exit with an error. `-q` / `--quiet` is accepted by all commands
and suppresses per-file progress output.

### Projects

When `zahlen.toml` exists in the current directory or a parent directory,
project commands manage dependencies, builds, and bundles against the shared
store without copying toolchains into the project directory.

| Command | Effect |
| --- | --- |
| `zpkg init [name]` | Scaffold `zahlen.toml`, `src/main.cpp` (when neither `main.cpp` nor `src/main.cpp` exists), and `.gitignore` entries. Pass `--force` to overwrite. |
| `zpkg add <pkg>...` | Add dependencies to `zahlen.toml`, install missing packages into the shared store, and write `zahlen.lock`. |
| `zpkg remove <pkg>...` | Remove dependencies from `zahlen.toml` and update `zahlen.lock`. An argument matching an installed toolchain ID still removes that toolchain. |
| `zpkg lock` | Resolve `zahlen.toml` against the store or remote and write `zahlen.lock`. |
| `zpkg sync` | Reconcile the store with `zahlen.toml` and update `zahlen.lock` when inside a project (without global flags such as `--activate` or `--dry-run`). |
| `zpkg build [options] [-- <cmake-args>...]` | Generate `.zpkg/generated/CMakeLists.txt` (unless a root `CMakeLists.txt` exists), configure, build, and link `compile_commands.json` into the project root. |
| `zpkg run [options] [-- <app-args>...]` | Build (unless `--no-build` is passed) and run the compiled executable. |
| `zpkg dist [--out <dir>] [options] [-- <cmake-args>...]` | Build and install the executable, `libzahlen_engine.so`, locked plugins and manifests, and declared `assets` into `dist/` (or `<dir>`) with `$ORIGIN/lib` runtime lookup. |
| `zpkg clean` | Remove the `.zpkg/` cache and build directory. |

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

`zahlen.toml` uses three tables: `[project]` (`name`, `version`, `engine`),
`[build]` (`sources`, `include_dirs`, `assets`, `type`, `remote`), and
`[dependencies]` (map of package or component names to version requirements).
`zahlen.lock` records the resolved toolchain ID, profile, ABI hash, and sorted
package closure with SHA-256 digests. Commit both files.

If a `CMakeLists.txt` exists in the project root, `zpkg build` and `zpkg dist`
configure that file instead of generating `.zpkg/generated/CMakeLists.txt`.
`build` and `dist` honor `CMAKE_BUILD_PARALLEL_LEVEL` and forward arguments
after `--` to CMake configure (for example,
`zpkg build -- -DCMAKE_PREFIX_PATH=/opt/sysdeps`).

Use `zpkg toolchain <subcommand>` (`list`, `info`, `use`, `prefix`, `env`,
`install`, `sync`, `remove`, `which`, `shims`, `verify`) whenever you want to
target the global store explicitly from inside a project directory.

### Installing and updating

| Command | Effect |
| --- | --- |
| `zpkg install [component ...]` | Install signed components from `official` (default: `application` from `latest`). |
| `zpkg install <path\|dir>...` | Verify and install local archives or directories. |
| `zpkg install <remote>` | Install every package from a configured remote. |
| `zpkg install <remote>:<name>` | Install one package and its required dependencies from a remote. |
| `zpkg sync` | Install the active toolchain's package set from a newer release into a new directory. |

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
  (written by `zpkg index`) list dependencies up front so `zpkg` downloads only
  the needed closure. Format-1 indexes omit them, so `zpkg` reads `requires[]`
  from `usr/share/zahlen/manifests/<package>.json` inside fetched archives.
  Archives remain the authority when both are present.
* Official installs and `--from` component installs always verify archive hashes
  and require a trusted signature over the index. Local path and bare remote
  installs check checksums and signatures only when requested with
  `--require-checksums` or `--require-signatures`.

```text
$ zpkg install upstream:zahlen-gltf
  closure    4 of 16: zahlen-engine zahlen-uischema zahlen-serialization zahlen-gltf
```

`sync` does not update toolchains in place. It installs the active toolchain's
packages and their dependency closure into a new toolchain directory. Without
`--activate`, it prints the `zpkg use <id>` command and leaves `ACTIVE` alone.
With `--activate`, it switches `ACTIVE` and reminds you that already-linked
binaries keep using the toolchain they were built against.

### Managing toolchains

| Command | Effect |
| --- | --- |
| `zpkg list [--files] [--json]` | List installed toolchains (active marked with `*`). |
| `zpkg info <id>` | Show compiler, profile, ABI, packages, and requirements. |
| `zpkg use <id>` | Set the active toolchain for future builds. |
| `zpkg prefix [id]` | Print the CMake prefix path (defaults to the active toolchain). |
| `zpkg env [id] [--shell posix\|cmd\|powershell]` | Print environment exports for building and running. |
| `zpkg which <tool>` | Print the path to an installed engine tool. |
| `zpkg remove <id> [--force]` | Delete a toolchain (`--force` is required to remove the active toolchain). |
| `zpkg remove --package <name>` | Delete one package using its recorded file list. |
| `zpkg shims enable\|disable` | Manage `~/.local/bin` (or `ZHLN_BIN_DIR`) shims that follow the active toolchain (POSIX only). |

### Verification, remotes, and keys

| Command | Effect |
| --- | --- |
| `zpkg verify <path\|dir\|remote>` | Run install verification checks without modifying the store. Accepts `--only`, `--toolchain`, `--require-checksums`, and `-s`/`--require-signatures`. |
| `zpkg index <dir> [--out <file>]` | Generate `index.json` describing the archives in `<dir>`. |
| `zpkg key add <file> [--name <n>]` | Trust a publisher's ed25519 public key. |
| `zpkg key list` | List trusted publisher keys. |
| `zpkg key remove <fingerprint>` | Remove a trusted key. |
| `zpkg remote add <name> <url>` | Register a local path, `file://`, or `https://` remote. |
| `zpkg remote list` | List configured remotes. |
| `zpkg remote remove <name>` | Remove a configured remote. |

The official release signing key at
[`packaging/keys/zahlen-release.pub`](../../packaging/keys/zahlen-release.pub) is
embedded in `zpkg` at build time. Planned key rotations ship dual-signed
transition releases so stores trusting either key can verify the upgrade. See
[Upgrading](../../docs/UPGRADING.md).

## Store layout

`ZHLN_ROOT` defaults to `${XDG_DATA_HOME:-~/.local/share}/zahlen` on POSIX and
`%LOCALAPPDATA%\zahlen` on Windows. `ZHLN_BIN_DIR` defaults to `$HOME/.local/bin`
on POSIX and `%LOCALAPPDATA%\zahlen\bin` on Windows.

```text
$ZHLN_ROOT/
├── store/<toolchain-id>/usr/{bin,lib,include,share}   # immutable payload
├── store/<toolchain-id>/zpkg/                         # install records
├── store/ACTIVE                                       # active toolchain id
├── active -> store/<toolchain-id>                     # POSIX symlink mirroring ACTIVE
├── keys/<fingerprint>.key                             # trusted publisher keys
├── remotes/<name>                                     # remote definitions
└── cache/<sha256>                                     # downloaded archives
```

Store behavior:

* **Relocatable.** No file inside the store records an absolute path, and the
  POSIX `active` symlink is relative.
* **Privilege guard.** `zpkg` refuses to run elevated unless `ZHLN_ROOT` is set
  explicitly (except `zpkg index`, which does not open a store). System roots
  such as `/usr`, `/opt`, `/etc`, and `%ProgramFiles%` are always rejected.
* **Archive safety.** Payload paths must stay under `usr/`. Absolute paths,
  `..`, backslashes, drive letters, colons, control characters, device nodes,
  duplicate files, and symlinks acting as path prefixes for other members are
  rejected before anything is written to the store.
* **Immutable selection.** `zpkg use` updates `ACTIVE` for subsequent lookups
  and does not rewrite existing binaries or their runtime search paths.

### Windows differences

* `shims` is not supported on Windows. Use `zpkg env --shell powershell` (or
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

`zpkg` verifies signatures but does not create them. Release jobs sign using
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

`utils/zpkg` is a standalone C++23 project with no link dependency on the
engine. GCC builds link `libstdc++` statically.

### Build and test

```sh
cmake -S utils/zpkg -B build-zpkg -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-zpkg
ctest --test-dir build-zpkg --output-on-failure
```

| Dependency | Used for | If missing |
| --- | --- | --- |
| simdjson | Parsing `toolchain.json`, manifests, and remote indexes | Build error. Pass `-DZPKG_SIMDJSON_DIR=` or init `extern/simdjson`. |
| toml++ | Parsing `zahlen.toml` and `zahlen.lock` (header-only, exceptions disabled) | Falls back to pinned `FetchContent` (see `utils/zpkg/CMakeLists.txt`). Override with `-DZPKG_TOMLPLUSPLUS_INCLUDE_DIR=`. |
| zlib | `.tar.gz` archives | Build error. |
| zstd | `.tar.zst` archives | `.tar.zst` rejected (`.tar.gz` still works). |
| OpenSSL | ed25519 signature verification | Built without `--require-signatures`. |
| libcurl | `https://` remotes | Only `file://` and local paths work. |

The test suite lives in `utils/zpkg/tests/main.cpp` and runs via `ctest`.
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
* Apply formatting and lint checks with `utils/zpkg/.clang-tidy`:

```sh
cmake -S utils/zpkg -B build/zpkg -G Ninja -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
clang-tidy -p build/zpkg --fix --fix-notes src/*.cpp tests/main.cpp
```
