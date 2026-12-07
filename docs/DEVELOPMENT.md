# Developing Zahlen itself

Audience: engine contributors working in this repository. Game developers should
start with [Consuming Zahlen](CONSUMING.md) instead of these source-build steps.
These notes describe the current branch, so release consumers should read the
documentation at their release tag.

## Build requirements

See [Requirements](REQUIREMENTS.md) for compiler and runtime requirements.
Source-build dependencies are listed in the
[development container](../docker/README.md) configuration.

## Build instructions

Depending on your `CMakeLists.txt`, the build system looks for Blender source
files in `./blender/`. Blender itself is optional: `cmake/BlenderProbe.cmake`
resolves it from `BLENDER_PATH`, then `PATH`, then standard platform install
locations, and reports the result as `ZHLN_HAS_BLENDER`. Without Blender, the
cook graph skips `.blend` extraction while textures, fonts, glTF, and the pak
still cook. Trees without `.blend` sources configure without Blender. Set
`-DZHLN_HAS_BLENDER=OFF` to disable Blender support, or `-DZHLN_HAS_BLENDER=ON`
to require it at configure time. Compiled assets usually live in
`resources/assets/` by convention.

Run `scripts/build.sh` and install any missing dependencies reported during
configure or build.

### Configuring the build (TUI)

In addition to `ccmake`, the repository includes a
[Kconfiglib](https://github.com/ulfalizer/Kconfiglib) menu for the `ZHLN_*`
switches, wired in as a CMake preset:

```sh
pip install -r scripts/requirements-menuconfig.txt    # once; optional
./scripts/menuconfig.sh                                # menu, then configure
```

The script opens the menu and, on exit, configures the same build directory from
the `.config` file it wrote. Pass a directory path to build somewhere other than
`build/menuconfig`, or pass `--no-configure` to stop after writing `.config`.

An already-configured directory keeps its existing generator. A fresh directory
uses Ninja (matching the presets), which you can override with
`MENUCONFIG_GENERATOR`. `cmake --preset menuconfig` runs the same flow.

Configuration precedence is explicit `-D` values first, edited `.config` values
second, and CMake option defaults last.

### Runtime data

See
[runtime directories](../include/ARCHITECTURE.md#9-runtime-directories--distribution)
for data and cache paths, and [CDN caching](../extensions/net/CDN/README.md) for
remote-cache configuration.

## Architecture

The optional source tree is split by role:

* `plugins/` contains asset formats and codecs.
* `extensions/` contains reusable engine subsystems plus network and platform I/O.
* `gameplay/` contains domain-specific systems and project integrations.
* `modules/` is reserved for core C++ module interfaces.

For the engine architecture, frame loop execution order, and deferred render
graph topology, see [include/ARCHITECTURE.md](../include/ARCHITECTURE.md).

## Tools

See the [host-program reference](../utils/README.md) for engine tools and the
[test guide](../tests/README.md) for running tests.

## Prebuilt entry-point development container

See [container usage](../docker/README.md) for image selection and local builds.

With Podman or Docker installed, run from a checkout of this repository:

```sh
scripts/dev-container.sh init
# Edit .zahlen-dev/main.cpp (initially copied from the image).
scripts/dev-container.sh build
scripts/dev-container.sh run --headless
scripts/dev-container.sh test
```

`build` syncs only `.zahlen-dev/main.cpp`, not engine or CMake edits. `reset`
removes container changes while keeping that local file, so copy any other edits
out before resetting. The container uses host networking, so run trusted code
only.

### Capture a frame

The `zahlen` executable can capture the sandbox scene to a PNG and exit:

```sh
./build/bin/zahlen --headless --width 320 --height 180 \
  --capture frame.png --frames 10
```

For capture flag semantics, see
[Application CLI flags](COMApp.md#built-in-cli-flags). With the persistent
container, capture to `/workspace/frame.png` and copy it out with
`podman cp zahlen-dev:/workspace/frame.png ./frame.png` (or `docker cp`).
