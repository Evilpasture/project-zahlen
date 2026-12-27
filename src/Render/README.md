# Renderer

This directory assembles scene rendering: frame data, pass ordering, material
pipelines, lighting, post-processing, and presentation. Shader implementations
live in [`resources/shaders`](../../resources/shaders/SHADER.md). The
[Vulkan backend](../Vulkan/README.md) provides device access, GPU resource
lifetimes, command recording, synchronization, and render-graph machinery.

## Code map

| Area | Start here |
|---|---|
| Renderer interface and persistent state | [Context.hpp](Context.hpp), [Renderer.hpp](Renderer.hpp) |
| Initialization | [Init.cpp](Init.cpp), [`Init/`](Init/) |
| Frame preparation and recording | [Frame.cpp](Frame.cpp), [Frame.hpp](Frame.hpp) |
| Scene graph assembly and execution | [GraphBuild.hpp](GraphBuild.hpp), [GraphBuilder.cpp](GraphBuilder.cpp) |
| Pass implementations | [`Passes/`](Passes/) |
| Pipeline construction | [`Pipelines/`](Pipelines/), [PipelineRegistry.cpp](PipelineRegistry.cpp) |
| Shadows and volumetric systems | [`Features/`](Features/) |
| Geometry, textures, and targets | [GeometryManager.hpp](GeometryManager.hpp), [TextureManager.hpp](TextureManager.hpp), [TargetManager.hpp](TargetManager.hpp) |
| Draw submission | [DrawQueueManager.hpp](DrawQueueManager.hpp), [DrawCommands.cpp](DrawCommands.cpp) |
| Output targets and presentation | [FrameDestinations.hpp](FrameDestinations.hpp), [PresentationSurface.hpp](PresentationSurface.hpp), [Presentation.cpp](Presentation.cpp) |
| UI | [`UI/`](UI/) |

For task/mesh selection, geometry streams, and culling constraints, see
[mesh shading](MESH_SHADERS.md).

## Frame and pass structure

`Renderer` holds persistent resources. `Frame` identifies the frame slot
and exposes the resources and transient state used while recording that frame.
Keep frame-local recording state separate from resources that survive frames.

`BuildFrameGraph` in `GraphBuild.hpp` assembles the scene pass pack.
`GraphBuilder.cpp` selects the anti-aliasing variant, binds logical graph
resources to renderer targets, and executes it. Read these together when
changing pass dependencies or output selection.

The scene pass pack groups work into:

- Shadow rendering and G-buffer culling, base rendering, and resolve; background,
  decals, and viewmodel contributions.
- Hierarchical depth and ambient-occlusion preparation.
- Sun shadow masking, clustered lighting, radiance-cascade GI, and emission.
- Lighting mips, opaque/translucent reflections, scene-color copy, and forward
  rendering.
- Bloom, optional FXAA or SMAA, and tonemap/output blit.

This is a navigation map, not an unconditional list of dispatches: settings and
resource availability control work inside passes. The pass pack and its declared
resource dependencies define execution. For example, the sun-shadow mask must
be produced before clustered lighting reads it.

## Algorithms and shader entry points

Paths below are relative to [`resources/shaders/`](../../resources/shaders/).

| Work | Host code | Shader sources |
|---|---|---|
| Meshlet culling and hierarchical depth | `Passes/Culling/`, `Passes/GBuffer/` | `culling.slang`, `hiz_generate.slang`, `basic_task.slang`, `basic_mesh.slang` |
| Material evaluation | `Pipelines/DeferredPBR.cpp`, `Passes/Forward/` | `material_model.slang`, `pbr_helpers.slang`, `basic.slang` |
| Clustered lighting | `Passes/Lighting/Clustered.*` | `cluster_*.slang`, `lighting.slang` |
| Shadows | `Features/Shadow.*`, `Features/ShadowAtlas.*`, `Passes/Lighting/SunShadowMask.*` | `shadow_atlas.slang`, `sun_shadow_mask.slang`, `sun_shadow_denoise.slang` |
| Ground-truth ambient occlusion | `Passes/Lighting/RayTracing.hpp`, `Passes/Culling/HiZGenerate.*` | `ao_gtao.slang`, `gtao_surface.slang` |
| Radiance-cascade GI | `Passes/Lighting/RayTracing.hpp`, `Passes/Lighting/RTGIComposite.*` | `rcgi_*.slang` |
| Reflections | `Passes/Lighting/Reflection.hpp`, `Passes/Lighting/ReflectionInputs.*`, `Pipelines/Reflection.*` | `reflection.slang` |
| Environment lighting | `IBLProcessor.hpp` | `ibl_bake.slang`, `brdf_lut.slang` |
| Volumetric fog | `Features/VolumetricFogSystem.*`, `Passes/Volumetric/` | `volumetric_*.slang` |
| Skinning and particles | `Pipelines/ComputeSim.*`, `Passes/Simulation/` | `skinning.slang`, `particle_update.slang`, `mesh_particle_update.slang` |
| Bloom, anti-aliasing, and output | `Passes/PostProcess/`, `Passes/AA/` | `bloom_*.slang`, `fxaa.slang`, `SMAA.slang`, `blit.slang` |

See the [shader guide](../../resources/shaders/SHADER.md) for material routing,
coordinate conventions, buffer access, and descriptor binding rules. Keep
algorithm equations and tuning rationale beside their shader implementations.

## CPU–shader data contract

`zshader` generates `ShaderBindings.hpp` and `GeneratedGpuTypes.hpp` from Slang
reflection. Change shader declarations rather than editing generated headers.

- [GPUABI.hpp](GPUABI.hpp) defines the host-facing scene payload limit and push
  layout; [GPUABI.cpp](GPUABI.cpp) exposes the generated layout.
- [GPUPack.hpp](GPUPack.hpp) and [GPUPack.cpp](GPUPack.cpp) pack host data into
  shader-facing representations.
- `Device::FrameHeapAddresses` in [Frame.cpp](Frame.cpp) selects
  the resources supplying generated frame-address fields.
- [PassPayloads.hpp](PassPayloads.hpp) and per-domain resource headers describe
  pass inputs. Resource binding and payload changes must agree with the shader
  declarations.

## Changing a rendering feature

1. Locate its pass and shader using the table above. Check the inputs, outputs,
   formats, and settings before changing the algorithm.
2. Update resource declarations and allocation when introducing targets or
   changing their formats. Wire the pass into the graph with its dependencies.
3. Update pipeline creation under `Init/` or `Pipelines/` as needed. There is no
   shader hot reload: shaders are generated from C++ declarations and checked by
   the shader/CLI layout tests, so a change lands by recompiling and relinking.
4. Rebuild to regenerate shader bindings and compile host/shader layout checks.
5. Add or update a render regression following the
   [render-test guidance](../../tests/INVARIANT_TESTING.md). For visual comparison
   tooling, see the [fidelity harness](../../samples/FidelityHarness.md).

For Vulkan object ownership, layout transitions, heap writes, and submission
rules, use the [backend reference](../Vulkan/README.md).
