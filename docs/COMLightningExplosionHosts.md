# Lightning and explosion VFX hosts

Find `ZahlenVFX` and link `Zahlen::VFX` (`zahlen_vfx`) for three host-owned VFX
systems: `CombatFX`, `Lightning::System` (`<VFX/Lightning.hpp>`), and
`Explosion::System` (`<VFX/Explosion.hpp>`).

## Lightning

Start the host, then call `Spawn(cloud, ground, camera, ConfigInfo)` with an
explicit camera position (there is no automatic main-camera fallback). Cloud and
ground positions are used as given, including cloud X and Z coordinates. Input
validation bounds subdivisions, width, current, time dilation, sound, and
emissive magnitude.

Calling `BeforeRender(engine, dt)` advances the stepped leader, Heidler
return-stroke, and exponential dissipation, updates emissive materials and
visible triangles, and submits the thunder audio event.

- `BoltState` is a POD diagnostic component exposed through `IEntities`.
- CPU geometry and GPU mesh handles are keyed by device generation. Rebinding
  does not re-upload, and device recovery re-uploads from retained geometry
  without resetting effect phase.
- Flash effects use owned flash and impact light entities rather than modifying
  global ambient exposure, so multiple active effects do not interfere with each
  other.

## Explosion

`Start`, `Spawn(SpawnInfo)`, and `BeforeRender` return typed errors.
`SpawnInfo::kind` selects either the artillery or standard-fireball preset,
driving particle distributions, drag and gravity, fire and smoke billboard
batches, four air fronts and a ground ring, a fading flash light, a 48-particle
mesh-debris emitter, procedural DSP audio, and autonomous crater projection and
fade.

Explosion effects are visual and audio only and do not apply blast impulses to
physics bodies.

- Simulation buffers and procedural textures live in host storage. Only POD
  `EmitterState` and `CraterState` diagnostic components are written to
  `IEntities`.
- Each host instance owns independent RNG state, texture handles, asset IDs,
  emitters, craters, and its resource entity. Six procedural textures, the
  debris mesh and material, and crater bindings are recreated automatically
  after device reset.
- Craters outlive their emitter, shrink during their final six seconds, and
  expire at 28 seconds.
- `Clear`, `Stop`, move assignment, pending destruction, and scene replacement
  affect only entities and resources owned by that host instance.
- Audio playback errors are ignored, while graphics and draw-submission failures
  return errors to the application loop.

## Demo scene

Run `zahlen-scene-host --terrain-demo --raster-only` to see the snow heightfield
and falling-body scene combined with `Lightning`, `Explosion`, and `CombatFX`.
Pausing through `HostUI` freezes effect clocks while resource rebinding and
rendering continue.
