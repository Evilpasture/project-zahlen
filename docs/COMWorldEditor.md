# World editor host

Find `ZahlenEditor` and link `Zahlen::Editor` (`zahlen_editor`), including
`<editor/GUIEditor.hpp>`. It exports the scene hierarchy, reflection-driven
inspector, component CRUD table, camera-ray G/R/S modal transforms, axis
constraints, confirm/cancel controls, and selection deletion. The standalone
`zahlen-editor` executable runs its own frame loop using `IFramePipeline`,
`HostUI`, selection and modal state, and primitive GPU recovery.

Input uses copied `HostInputInfo` values, and rotations use `Quat`.

## Frame and document behavior

- **Paused startup:** Simulation starts paused while input, picking, inspector
  updates, camera movement, font re-upload, and rendering keep running. While
  paused, `AdvanceFrame` receives `dt = 0` and the editor updates its camera
  before `FinishFrame`.
- **Viewport and picking:** Panel rectangles determine the center viewport.
  Picking and modal unprojection use that same rectangle and Vulkan Y-down NDC.
  `IGraphicsDevice::SetViewport(viewport)` updates the active render viewport
  via `SettingKind::Viewport` in `ApplySettingsRaw`, validating the full
  settings slice before committing any change. Read it back with `Viewport()`.
- **Primitives and provenance:** The five Add Shape actions use `IAssetLibrary`
  procedural shapes and respect the host's `buildBLAS` setting. Empty objects
  receive source provenance, which document extraction preserves. In scene
  documents, `extent` is the plane extent or round-primitive radius, while
  cylinder and cone `halfExtents.y` hold their half-height. Primitive shapes
  round-trip across TOML save, read, and instantiate.
- **Primitive GPU recovery:** Primitive material source values stay in a
  generation-keyed host table. On cache clear, live owned meshes rebind. On
  device loss, primitive mesh and material data are recreated, published after
  ownership replacement, and keep their entity IDs, physics, and selection
  state. Imported prefabs still require explicit preparation and rebuild through
  their format library.
- **Saving and sessions:** `Ctrl+S` writes `scene.toml`, and the `Save` API
  accepts any target path. Parsing, validation, creation, and session errors
  preserve their typed error codes. Each session retains its engine reference,
  rejects calls before `Start` or against a different engine, restores the
  previous viewport on `Stop` or destruction, and cancels any unfinished staged
  frame. Edited entities stay owned by the world rather than the UI.

## Running `zahlen-editor`

```sh
zahlen-editor --headless --frames 3 --raster-only --width 800 --height 480 --validation-mode Off
zahlen-editor --scene scene.toml --headless --frames 2 --raster-only --validation-mode Off
```

Headless runs require a bounded `--frames` count, while windowed editing runs
without a frame limit. Pass `--raster-only` to skip BLAS creation on software
Vulkan drivers.
