Toolchain `{{TOOLCHAIN_ID}}` built with {{COMPILER}} {{COMPILER_VERSION}}.

* minimum glibc: **{{GLIBC_BASELINE}}**
* release key fingerprint: `{{KEY_FINGERPRINT}}` (pinned in `packaging/keys/zahlen-release.pub`)
* window backends: `{{WINDOW_BACKENDS}}`

## Install

Download `zahlen-linux-x86_64` and `SHA256SUMS.tools` from this release, verify
the checksum, and place `zahlen` on `PATH`:

```sh
sha256sum -c SHA256SUMS.tools
install -m 755 zahlen-linux-x86_64 ~/.local/bin/zahlen
```

Install Application and its dependencies from this release. `zahlen` verifies
archive checksums and signatures against the pinned release key:

```sh
zahlen install --version {{RELEASE_TAG}}
```

If you downloaded the release archives to a local directory for offline use,
install from that directory instead:

```sh
zahlen install . --require-checksums --require-signatures
```

## Upgrade

Update an existing store to this release and activate the new toolchain:

```sh
zahlen sync --version {{RELEASE_TAG}} --activate
```

Switch to the latest release at any time with `zahlen sync --activate`.

## Documentation

* [Requirements](https://github.com/Evilpasture/project-zahlen/blob/{{RELEASE_TAG}}/docs/REQUIREMENTS.md): supported compilers, runtime libraries, and Vulkan drivers
* [Consuming Zahlen](https://github.com/Evilpasture/project-zahlen/blob/{{RELEASE_TAG}}/docs/CONSUMING.md): CMake setup, building, and deployment
* [First Game](https://github.com/Evilpasture/project-zahlen/blob/{{RELEASE_TAG}}/docs/FIRST_GAME.md): creating a scene with physics and input
* [Upgrading](https://github.com/Evilpasture/project-zahlen/blob/{{RELEASE_TAG}}/docs/UPGRADING.md): switching toolchains, pinning versions, and removing old installs
