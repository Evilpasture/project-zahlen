# Test portfolio: what earns a suite while the API is still moving

Two separate problems look like one:

1. Maintenance-phase test coverage is being paid on an engine whose public API is
   in daily churn.
2. A clean test *framework* removes syntax, not coupling. `Expect(a) == b` makes a
   test short; it does nothing about a suite that writes `GraphicsSettings`, the
   camera singleton and light components itself. And an agent (or a human in a
   hurry) copies the median neighbouring file, not the newest one -- so a
   framework that permits six shapes teaches the oldest shape.

The answer to (2) is removal, not bookkeeping: `tests/helpers/TestScene.cpp` owns
the one place a test names `GraphicsSettings`, the camera singleton or a light
component, and `configure/check_test_scene_coupling.py` keeps two absolute rules
over `tests/` -- no `PatchSettings` in `tests/render/`, no `main()` anywhere --
both counts of zero, so a settings rename edits one file and there is no ledger
to keep in step. The remaining shape preferences are guidance in
`tests/README.md` and the smallest worked example, not numbers a configure step
compares.

This file is the answer to (1): the portfolio decision, recorded.

## Kept (high return even while the API moves)

| Kind | Examples | Why it survives a rename |
| :--- | :--- | :--- |
| Concurrency, memory, containers | `threading/TestSyncPrim`, `threading/TestTaskSystem`, `core/TestContainers`, `core/TestSoA` | Exercises invariants of primitives, not engine policy |
| ABI and layout | `core/TestCOM` (vtable/layout audits), `core/TestMangle` | This *is* the contract; a break here is the bug |
| Pure algorithms and codecs | `core/TestMath`, `core/TestOptional`, `core/TestEnumFlags`, `asset_cooking/TestRadiance`, `extras/TestNetworkWire`, `extras/TestBSPMaterials`, `image/TestImage` | No engine data structures in the loop |
| GPU regression invariants | `render/TestNegativeScale`, `TestTextureTransforms`, `TestTransparentMaterials`, `TestUnlitMaterials`, `TestMorphPosePass`, `TestRayTracedNoiseStability`, `TestRayTracedReflectionNoise` | The pixel outcome is the specification |

`core/TestRayTracedNoiseMetrics` stays for the same reason as the codec suites: it
verifies that the noise metric *can tell the two failure modes apart*, and its
header is still used by both ray-traced suites above.

## Cut in this change

Deleted with their CMake groups:

- `core/TestCOMBoundary.cpp` (~1,200 lines) and `core/TestCOMPhase2.cpp` -- every
  overload, raw method and error variant of the COM surface. `check_com_boundary.py`
  already enforces the boundary statically at configure time, and `core/TestCOM.cpp`
  keeps the layout/vtable audit that actually cannot be checked by a linter.
- `extras/TestFallbackHost.cpp`, `TestBenchmarkHost.cpp`, `TestConsoleHost.cpp`,
  `TestEditorHost.cpp`, `TestRuntimeControls.cpp` -- host policy wrappers for one
  composition. The `utils/` hosts and `samples/` exercise the same paths end to end.
- `extras/TestCharacterController.cpp`, and `TestCameraHosts.cpp` (the frame
  pipeline it shared a target with keeps its own suite).
- `extras/profile/TestPerformance.cpp` -- it included `PerfBaseline.hpp` and
  benchmarked nothing: four smoke loops named like a performance suite. The timed
  suites live in `render/TestRenderPerformance.cpp`.
- The duplicate `TestCombatFX.cpp` registration (`Extras_CombatHost`); the
  `render/extras/` target still builds it once.

## Migrated

Direct scene-state writes in the render suites went from **146 (28 files) to 37
(16 files)**; every `PatchSettings` call in `tests/render/` is gone.

- Recipe surface: `SetupLitScene`, `ApplyCaptureSettings`, `PlaceCamera`
  (engine or registry), `AddSun`, `AddPointLight`, `SetAntialiasing`. Every
  `CaptureSettings` default is the engine's own default, so a recipe that names
  three fields changes exactly those three -- a suite moving onto the recipe
  keeps the pixels it asserted.
- Settings migrated in `TestPBR`, `TestClusteredLighting`, `TestReflections`,
  `TestMeshShaders`, `TestRenderDistanceStability`, `TestRenderPerformance`,
  `TestAmbientOcclusion`, `TestDescriptorHeaps`, `TestDescriptorHeapsParallel`,
  `TestDecal`, `TestViewportSubregion`, `TestRayTracedShadows`,
  `TestRayTracedNoiseStability`, `TestRayTracedReflectionNoise`,
  `TestRTRPBRReflection`, `TestRenderHIZ`, `TestRenderPipelines`,
  `TestEmissiveShading`, `TestNegativeScale`, `TestTextureTransforms`,
  `TestViewmodel`, `TestCameraLookAt`, `TestUnlitMaterials`,
  `TestTransparentMaterials`.
- What is still deliberate direct: four bespoke camera writes (bounds fitting in
  `TestGLTFSampleAssets`, a near/far closeup in `TestMeshShaders`, two per-frame
  orbit writes in `TestRenderPerformance`), and the sun/point-light spawns in
  suites that build multi-light rigs inline. Those are scenario *content*, not a
  settings mirror: no cap watches them, and each migrates when someone is
  already editing that suite.
- `CaptureSettings` and `CameraSetup` are field-optional and `ApplyCaptureSettings`
  writes only what a call names, so a mid-test toggle (`{.postMode = 2}`,
  `{.rayTracedReflections = false}`) leaves exposure, AO, SSR and the AA mode
  alone. A suite that wants a known starting point asks for
  `CompleteCaptureSettings()`, which reads the engine's own defaults instead of
  restating them.

## Trimmed in this change

- `extras/TestApplication.cpp`: the five reflected-CLI/config cases are gone --
  they pinned `EngineConfig` field names and `--flag` spellings through reflection,
  the exact surface that churns. The behavioural cases stay: CLI early exits,
  preparation ordering, layer tick ordering and the frame pacer.
- `extras/TestPlugin.cpp`: 923 -> 398 lines. The per-plugin dynamic-load
  permutations (`freecam`, `screenshot`, `terrain+vfx`, Lua VM, glTF/BSP
  importers, capability isolators, raw `dlsym` of a mangled entry point) are
  gone; the manifest parser, graph/registry ordering and the malformed/missing
  chain rejection cases stay, because those assert logic rather than a wrapper's
  shape.
- `extras/TestCDN.cpp` and `extras/TestRemoteAsset.cpp` stay: they assert cache
  and retry semantics, not overload shapes. They are watched, not cut.

## Still scheduled
- Suites that still declare a `struct *Suite` or use `ExpectEq`-family calls
  migrate opportunistically: there is no count watching them, so a migration
  lands when a file is being edited anyway and never as its own cleanup pass.
- The remaining inline light rigs (suites stacking several lights with per-light
  position, colour and intensity) move to `AddSun`/`AddPointLight` the same way.
  `TestGLTFSampleAssets`' bounds fitting and `TestRenderPerformance`'s two
  per-frame orbits are per-frame camera animation, not setup, and stay inline.

## Rules of thumb for new tests

1. Assert public behaviour only (`check_tests_public_api.py` enforces it), and
   prefer a pixel/outcome assertion over a call-shaped one.
2. One test function proves one sentence. If the sentence needs "and", split it.
3. Never assert an overload's existence. If a wrapper can be deleted without any
   test failing, that is information about the API, not about the tests.
4. Build scenes through the `Scene` recipes; if a recipe does not cover the
   scenario, add the scenario to the recipe file rather than inlining the setup.
5. A new file is a `test_*` function or a suite struct ztest discovers -- no
   `main()` -- and a render suite states its scene through the recipes; both are
   hard failures at configure time, for every file, new or old.
