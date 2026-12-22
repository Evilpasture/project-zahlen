# Consuming Zahlen as a game developer

This guide covers building a game against released Linux x86_64 Zahlen packages.
If you are using an older release, read the copy of this guide at that release
tag.

## Prerequisites

See [Requirements](REQUIREMENTS.md) for compiler versions, runtime libraries,
windowing, and Vulkan driver support.

## 1. Get zpkg

Download `zpkg-linux-x86_64` from the
[GitHub release](https://github.com/Evilpasture/project-zahlen/releases) you
plan to use, make it executable, and place it on `PATH`. Before running it,
verify it against `SHA256SUMS.tools` from the same release. Checksums detect
file corruption, though they are not an independent source of publisher trust.

To build `zpkg` from source, you need a C++23 compiler with simdjson and zlib.
`toml++` is used from the system when available and fetched automatically
otherwise. OpenSSL adds signature verification, zstd adds `.tar.zst` support,
and libcurl adds `https://` remotes. See the
[zpkg build reference](../utils/zpkg/README.md#building).

## 2. Install the engine

Official release archives are signed. `zpkg install` verifies their signatures
and checksums, then installs Application and its dependencies from the latest
release:

```sh
zpkg install
```

Key rotation releases are dual-signed so stores trusting either key can verify
the transition. See [Upgrading](UPGRADING.md) for version management.

To pick specific components or pin a release:

```sh
zpkg install application image
zpkg install application --version <release-tag>
```

The first installed toolchain becomes active. Later installs preserve the active
selection until you switch with `zpkg use <id>` or run `zpkg sync --activate`.
Repeated installs keep packages that are already present. Run `zpkg list` to see
installed toolchains and `zpkg prefix` to print the active prefix (or pass
`zpkg prefix <id>` for reproducible builds). `zpkg --version` prints the
manager's date-based version, while `zpkg list` and `zpkg info` show the
installed engine toolchain version.

For offline archives and custom remotes, see the
[zpkg reference](../utils/zpkg/README.md#commands).

## 3. Create and build your game

Initialize a project directory with `zpkg`:

```sh
mkdir my-game && cd my-game
zpkg init
```

`zpkg init` creates `zahlen.toml`, `src/main.cpp`, and `.gitignore` entries for
`.zpkg/`, `dist/`, and `compile_commands.json`. Add optional modules with
`zpkg add`, which updates `zahlen.toml`, installs missing packages into the
shared store, and writes `zahlen.lock`:

```sh
zpkg add gltf freecam
zpkg build
```

Commit `zahlen.toml` and `zahlen.lock` for reproducible builds. On another
machine, run `zpkg sync` or `zpkg build` to fetch the locked packages. Build
artifacts and the generated CMake project live under `.zpkg/`, and
`compile_commands.json` is linked into the project root for editors.

The toolchain file expects a supported GCC release (see
[Requirements](REQUIREMENTS.md)), searching for `g++` or a version-suffixed
`g++-<major>` binary. Override it with `-DCMAKE_CXX_COMPILER=...` or `CXX` if
your compiler lives elsewhere. Pass extra CMake configure arguments after `--`,
for example `zpkg build -- -DCMAKE_PREFIX_PATH=/opt/sysdeps`. The package
config checks compiler ABI and C++26 reflection support, enables C++26 with
reflection, adds the active prefix to package search paths, sets runtime library
paths for the build tree, and propagates `-fno-exceptions` and `-fno-rtti` where
required.

To add a layer, scene, physics, and input, continue with
[From an empty host to a first scene](FIRST_GAME.md).

### Use a custom `CMakeLists.txt`

If you need full control over CMake, place a `CMakeLists.txt` in the project
root using the minimum CMake version from [Requirements](REQUIREMENTS.md).
`zpkg build` and `zpkg dist` configure that file directly instead of generating
one under `.zpkg/generated/`.

```cmake
cmake_minimum_required(VERSION <min-cmake-version>)
project(MyGame LANGUAGES CXX)
find_package(ZahlenApplication CONFIG REQUIRED)
add_executable(my-game src/main.cpp)
target_link_libraries(my-game PRIVATE Zahlen::Application)
```

You can also invoke CMake directly with the installed toolchain file:

```sh
cmake -S my-game -B build --toolchain="$(zpkg prefix)/share/zahlen/ZahlenToolchain.cmake"
cmake --build build
```

## 4. Run

```sh
zpkg run -- --help
zpkg run
# Capture after ten completed frames, then exit:
zpkg run -- --headless --frames 10 --capture frame.png
```

Pass `--no-build` to launch the existing compiled binary without invoking CMake.
Application supports `--frames`, `--capture`, `--headless`, and `--fps-limit`.
Run `zpkg run -- --help` for the full list of command-line options.

### Deploy

`Zahlen::Engine` links against the prebuilt `libzahlen_engine.so`, while source
packages such as `Zahlen::Application` compile directly into your build. During
development, CMake configures a build-tree RPATH pointing into the `zpkg` store.

Build a relocatable bundle under `dist/` (or pass `--out <dir>`):

```sh
zpkg dist
```

`zpkg dist` installs the executable, `libzahlen_engine.so`, locked plugins and
manifests under `lib/zahlen/plugins/`, and directories listed in
`[build].assets` in `zahlen.toml`. It sets the executable runtime search path to
`$ORIGIN/lib`. To debug shared-library lookup issues locally when running a
binary outside `dist/`, set `LD_LIBRARY_PATH`:

```sh
LD_LIBRARY_PATH="$(zpkg prefix)/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" ./.zpkg/build/release/my-game
```

## License

[GPL-3.0-or-later](../LICENSE.md).
