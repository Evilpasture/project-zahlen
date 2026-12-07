# Terrain and CombatFX hosts

`zahlen_terrain` (`<Terrain/Terrain.hpp>`) manages independent CPU terrain
documents and uploads meshes, material bindings, entities, and Jolt physics
heightfields through engine capabilities (`TerrainGeometry` holds the shared CPU
generation algorithm). Each host retains its engine reference, supports multiple
independent owners and `ClearScene`, and republishes assets after device
recreation. Attach replacement mesh ownership before registration, because
replacing the ownership component unregisters the previous asset ID.

`zahlen_vfx` (`<VFX/CombatFX.hpp>`) provides a host-owned combat effects system
with impact decals, procedural fallback textures, particles, rings, tracers, and
audio events, isolating presets and state per instance. `Lightning` and
`Explosion` also live in `zahlen_vfx` (`Zahlen::VFX`). See
[Lightning and explosion VFX hosts](COMLightningExplosionHosts.md).

## Demo scene

Run the snow terrain and combat effects demo with:

```sh
zahlen-scene-host --terrain-demo --raster-only --frames 180
```

It spawns a heightfield with falling bodies, periodic impacts, decals, sparks,
tracers, rings, and audio events, with pause and quit controls in `HostUI`.

## Layer error handling and captures

Application layers can return `void` or `std::expected<void, COM::Error>` from
`Start`, `Tick`, and `BeforeRender`, preserving the typed error value:

- If `Start` fails, `App` stops every layer already entered (including the
  partially started failing layer) in reverse order. Later layers are not
  started or stopped.
- If `Tick` fails, remaining callbacks and rendering for that frame are skipped,
  and cleanup runs before engine shutdown.

The query/copy frame-capture API does not cache buffers internally, so
screenshot and video hosts should retain and reuse a persistent `CaptureBuffer`.
