# Vulkan backend

Backend reference for contributors implementing renderer features in
[`src/Render`](../render/README.md) or changing Vulkan infrastructure here.
This directory owns device access, resource wrappers, synchronization, and graph
execution machinery. Scene algorithms and shader integration belong to the
[renderer guide](../render/README.md).

---

## 1. Architecture

The renderer is a C++26 Vulkan subsystem organized by responsibility. It calls Vulkan through Volk directly where appropriate and keeps policy, ownership, and error handling in the module that owns each domain; there is no parallel procedural C façade.

* **`core/`** owns instance/device setup, physical-device selection, and typed handles.
* **`presentation/`** owns surfaces, swapchains, pacing, and presentation.
* **`execution/`** owns command recording, synchronization, queue submission, and barriers.
* **`memory/`** owns VMA-backed resources, staging, texture uploads, and render targets.
* **`pipeline/`** owns shader, descriptor, sampler, and pipeline construction.
* **`diagnostics/`** owns validation routing, GPU fault reporting, address-binding tracking, and acceleration-structure helpers.
* **`graph/`** provides image/layout and render-graph abstractions used by the renderer.

`Rendering.hpp` is the umbrella include for the Vulkan subsystem. Its `VulkanHeader.hpp` include establishes Volk's dispatch declarations before the domain headers.

### Vulkan Loading (Volk)

The renderer does **not** link the Vulkan loader. [Volk](https://github.com/zeux/volk), pinned in `extern/volk`, acquires it at runtime and dispatches Vulkan calls through its function pointers:

* `VulkanHeader.hpp` includes `volk.h`; include it (through `Rendering.hpp`) before any header that pulls in Vulkan declarations.
* `EnumerateInstanceExtensions()` and `Instance::Create()` call `volkInitialize()` before using instance-level dispatch. `Instance::Create()` loads its newly created instance; `ContextBuilder` also initializes Volk and loads the supplied `InstanceView`, including when borrowing an external instance. Device setup calls `volkLoadDevice()` after `vkCreateDevice()`.
* Loader initialization failure is returned through `Instance::Create()` and `ContextBuilder` instead of causing a link-time dependency on a Vulkan loader.

Volk's dispatch tables are process-global in this build. The supported Engine path currently permits one library-owned Vulkan instance at a time; an internal dispatch lease refuses a concurrent second instance rather than silently replacing dispatch state. Until per-instance/per-device Volk tables are added, callers must not let a second logical device/context rebind the global device table while another is active. A borrowed `InstanceView` does not claim ownership or extend the external instance's lifetime; the host must keep it alive through its `Context` and dependent resources, and coordinate any use of Volk's global tables with other contexts.

### Instance Creation and Context Builder

`Vk::Instance::Create()` creates an owning `Vk::Instance`; `ContextBuilder` creates the logical device and context. Pass a `Vk::Instance&&` to `ContextBuilder::Instance()` to transfer ownership into the resulting context. Pass an `InstanceView` to borrow instead; constructing a view from a raw `VkInstance` is explicit (`InstanceView{raw}`), and the external owner must outlive the context and its resources. The context destroys only an instance it owns.

### Diagnostics Ownership (Vk::GPUDiagnostics)

`Vk::Instance` owns only its `VkInstance` handle and optional validation messenger, forwarding validation diagnostics directly to `ZHLN::Log<ZHLN::LogSeverity::Error>(kVkLog, ...)` / `ZHLN::Log<ZHLN::LogSeverity::Warning>(kVkLog, ...)` with zero heap-allocated callback state or test-sink plumbing. `kVkLog` is `inline constexpr ZHLN::LogChannel {"Vulkan"}` declared in `src/Vulkan/`: the channel is a name the subsystem owns, not an enum value Core has to know.

* `Vk::GPUDiagnostics` owns `GPUAddressTracker` directly in-place and manages the `VK_EXT_device_address_binding_report` messenger for the logical device's lifetime, detaching before device/instance teardown.
* Sinks (such as automated tests or fidelity harnesses) intercept those lines via `ZHLN::SetLogSink()`, and match them on `LogSource::channel == "Vulkan"` (with `severity == Error` for validation failures) rather than plumbing test counters through `EngineConfig`, `RenderContext`, or `Vk::Instance`.

### One dispatch table per image

Volk's table is **per-image** (`visibility(hidden)` on the pointers, by volk design), while its entry points (`volkInitialize`, `volkLoad*`) are exported. If an executable embeds `zahlen_vulkan`'s archive *and* links `libzahlen_engine.so` (the extras GPU tests do, through the extras targets they link), the executable's copy of those entry points preempts the engine's calls: the loader gets acquired into the *executable's* table while the engine's stays `NULL`, and the first `vk*` call jumps to `0x0`. `zahlen_vulkan` is therefore built with `C_VISIBILITY_PRESET hidden` / `CXX_VISIBILITY_PRESET hidden`, so every symbol in the archive binds intra-image in whichever binary links it. This replaced a linker version script that listed `volk*`, `vma*` and hand-written mangled globs: the script was ELF-only and leaked ~960 C++ symbols (`_ZN13VmaJsonWriter...` is not matched by `vma*`), whereas the compiler hides mangled names it was never told about. Consequences:

* The engine `.so` always initializes and dispatches through **its own** table, regardless of what an executable embeds.
* An executable-embedded copy has its own table, initialized on demand via Volk — but it never sees the engine's instance/device pointers, so **executable-side code must not call device-level `vk*` directly**; it goes through the engine's (or renderer's exported) API. Windows PE and macOS two-level namespaces bind intra-image by default and don't need the script.

---

## 2. The Lifetime Model (RAII)

Vulkan requires explicit, manual destruction of every allocated resource. ZHLN mitigates the risk of memory leaks and double-frees through three strict rules:

### Rule 1: No Naked Handles
Naked Vulkan handles (`VkBuffer`, `VkImage`, `VkPipeline`) are rarely exposed directly to engine systems. They are always owned by a lifetime wrapper:
* **`Handle<T, Deleter>`:** Manages non-logical-device resources (e.g., `VkSurfaceKHR`, `VkInstance`).
* **`DeviceHandle<T, Deleter>`:** Manages logical-device-bound resources. It holds a reference to the owning `VkDevice` to execute its destructor when the wrapper goes out of scope.

### Rule 2: Move-Only Semantics
All C++ resource wrappers delete their copy constructor and copy assignment operators. They can only be moved. When a resource is transferred, the original container is nullified via `std::exchange()`, preventing double-destruction when the temporary goes out of scope:
```cpp
// Correct Transfer
Vk::Buffer gpuBuffer = std::move(stagingBuffer);

// Compiler Error
Vk::Buffer illegalCopy = gpuBuffer;
```

### Rule 3: Memory-Managed Allocations (`Buffer` & `Image`)
Physical resources (vertex buffers, uniform buffers, textures) require both a Vulkan handle and a Vulkan Memory Allocator (`VmaAllocation`) handle.
* The `Buffer` and `Image` classes manage **both** handles simultaneously.
* Destroying a `Buffer` or `Image` automatically frees its allocated GPU memory via `vmaDestroyBuffer` or `vmaDestroyImage`.
* A buffer counted in `T` says so: `Vk::TypedBuffer<T>` allocates `count` elements, reports `Count()`, and `Map()` hands back a `MappedRegion<T>` whose `Data()` is already a `T*`. `Vk::Buffer` stays for allocations that are genuinely bytes -- a staging ring, a BLAS scratch, one allocation holding two different vertex streams.
* The device address a buffer was created with is the buffer's own (`Address()`, captured once inside `Create()` when `ShaderDeviceAddress` was asked for), and a `BufferSlice` built from it carries it. Nothing keeps an address beside a buffer, and nothing queries one per frame.
* Mapped CPU-visible memory is managed via `Buffer::Map()`, which returns a scoped `MappedRegion` that flushes the written cache-lines when it goes out of scope. CPU-visible buffers are created persistently mapped (`VMA_ALLOCATION_CREATE_MAPPED_BIT`), so no `vmaMapMemory()` / `vmaUnmapMemory()` pair is involved; a buffer that has no persistent mapping to hand out is reported as an `ErrorCode` rather than as a null `data` pointer.

---

## 3. Image Layouts & Render Passes

One of Vulkan's steepest requirements is managing image layout transitions (e.g., transforming a texture from a `TRANSFER_DST` layout during upload to a `SHADER_READ` layout during drawing). ZHLN handles this using a compile-time type contract.

### State Transitions (`TypedImage<Layout>`)
Instead of tracking layout states at runtime with mutable variables, layouts are baked into the type of the image wrapper:
```cpp
// Represents an image whose current state on the GPU is undefined
Vk::TypedImage<VK_IMAGE_LAYOUT_UNDEFINED> rawTexture;

// Compiling this function records a pipeline barrier and yields a new type:
auto readableTexture = Vk::Transition<VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL>(cmd, rawTexture);
```
If you attempt to bind a `TypedImage<VK_IMAGE_LAYOUT_UNDEFINED>` to a render pass that expects a shader-readable image, the C++ compiler will generate a compilation error.

### Images You Do Not Own (`ImageSlice`)
Not every image a pass draws into is ours: a swapchain image belongs to the swapchain, a render texture to the bindless arrays that publish it. Those arrive as a `Vk::ImageSlice` -- handle, view, extent, format -- and become the `TypedImage` a pass records against when the pass says which layout it is in:
```cpp
// `slice` is the image; the layout is the pass's to declare, not the image's to have
const auto image = slice.Assume<VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL>();
```
`Vk::RenderTarget<F>` is the owning counterpart (VMA allocation, compile-time format, the view created with it), and `Vk::AssumeLayout<L>(target)` converts one of those; `Vk::MakeSlice(...)` builds a slice from the raw pieces a 2D image arrives as.

### The Dynamic Pass Builder
Render passes are recorded using a fluent, builder-style interface that wraps Vulkan's Dynamic Rendering API:
```cpp
Vk::DynamicPass(colorRenderTarget.extent)
    .AddColor(colorRenderTarget, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, clearColor)
    .AddDepth(depthRenderTarget, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_DONT_CARE, 1.0f)
    .Execute(cmd, [&]() {
        // Record draw commands here...
    });
```
This encapsulates `vkCmdBeginRendering`, sets up the dynamic viewports, scissors, and execution states, and automatically calls `vkCmdEndRendering` when the lambda finishes executing.

### Automatic frame-graph instrumentation

`CompileTimeFrameGraph` can instrument every pass at its execution boundary. Pass
bodies should not contain profiler scopes or breadcrumb calls:

A pass is a self-describing struct, not a closure: it inherits
`Vk::RenderPass<"Name", Usages...>` and implements `operator()`. The name in that
inheritance is the single source of truth for both systems.

```cpp
enum class Stage : uint8_t { GBuffer, Lighting, PostProcess };
Profiler::GpuProfiler<Stage> profiler;
Vk::GPUDiagnostics diagnostics;

struct LightingPass: Vk::RenderPass<"Lighting", Vk::ShaderRead<GBuffer>, Vk::ColorWrite<Hdr>> {
    RenderContext::Impl& impl;

    // A raster pass that wants the automatic render-pass wrapper takes the
    // context; one that opens its own `Vk::DynamicPass` takes the command
    // buffer.
    void operator()(Vk::RasterPassContextBase& ctx) const noexcept {
        RecordLighting(impl, ctx.Cmd());
    }
};

auto graph = Vk::MakePassPack(LightingPass {impl}).BuildGraph();

graph.Execute(cmd, binder, frameIndex, &profiler, &diagnostics);
```

Immediately before each pass, the graph writes a checkpoint with
`PassType::name`. It then uses `Reflect::StringToEnum<Profiler::StageType>` to
resolve a profiling stage with the same name, writes its start timestamp,
records graph barriers and pass commands, and writes the end timestamp. A stage
enum may intentionally be a subset of the graph: a pass with no matching enum
still receives a breadcrumb but consumes no timestamp queries. Both pointers are
optional, so an uninstrumented execution has no runtime instrumentation calls.

The built-in path uses allocation-free `VK_EXT_debug_utils` labels. It creates
no marker buffers and consumes no VRAM. No proprietary diagnostics SDK is
included or linked, and none of this native machinery is exposed through
`Render.hpp` or gameplay code.

When a validation mode is requested (not `Off`), the Vulkan device builder also opts into
`VK_EXT_device_address_binding_report` only when the instance's debug-utils
binding messenger is available and the device supports both the extension and
the `reportAddressBinding` feature. This is a **device** extension; the instance
enables `VK_EXT_debug_utils` and creates a separate INFO-only messenger for its
binding events. The callback's outer `pObjects` array supplies the
object type, handle, and optional debug name (the extension payload itself only
contains address, size, flags, and bind/unbind type). The thread-safe
`GPUAddressTracker` records live ranges, preserves aliases/split unbinds, and
resolves KHR/EXT device-fault addresses to object-relative offsets. While
tracking is active, VMA-created buffers and images receive fallback debug names
with their usage/size or format/extent; semantic names such as geometry buffers,
joint palettes, instance-data buffers, and descriptor heaps replace those where
available.
Additional resources can use `Vk::Debug::SetObjectName` or `SetBufferName` to
associate names with live ranges. If validation is off or the extension/feature
is unavailable, the engine continues without address tracking or generated
names.

A renderer integrator can provide a native backend at build time with
`ZHLN_GPU_DIAGNOSTICS_BACKEND_SOURCE`; optional SDK binaries are supplied via
`ZHLN_GPU_DIAGNOSTICS_BACKEND_LIBRARIES`. Both remain outside source control.
The backend source is compiled as part of `zahlen_vulkan`, where Vulkan handles
already belong, and implements the single internal factory:

```cpp
#include "Rendering.hpp" // Renderer integration code only.

namespace ZHLN::Vk {
GPUCrashTrackerCallbacks CreateConfiguredGPUCrashTracker(
    GPUVendor vendor,
    VkDevice device,
    VkPhysicalDevice physical,
    DiagnosticConfig config
) {
    if (vendor == GPUVendor::NVIDIA) {
        return MakeGPUCrashTrackerCallbacks(
            MyAftermathBackend::Create(device, physical, config)
        );
    }
    return {};
}
} // namespace ZHLN::Vk
```

The renderer invokes this factory once, after native device creation. Gameplay
only sees the original object API: `RenderContext::Create(window, config)`.

---

## 4. Resource Binding & Layouts

### Vertex Layout Definition
Vertex structures are declared as standard C++ structs and reflected using the `ZHLN_REFLECT_VERTEX` macro:
```cpp
struct CustomVertex {
    float position[3];
    float uv[2];
};
ZHLN_REFLECT_VERTEX(CustomVertex, position, uv);
```
This automatically registers the vertex stride, input rate, and attribute locations (mapping `position` to `location = 0` and `uv` to `location = 1`) with any pipeline configured to use `CustomVertex`.

### Stencil Presets

A `VkStencilOpState` is eight fields, and the two states a pass actually wants —
"stamp a tag" and "test the tag" — differ in two of them. `PipelineBuilder`
carries those two as presets (`pipeline/PipelineBuilder.hpp`), each of which
installs the state on both faces:

```cpp
// CSG Write: replace the stored value with 1 wherever the volume passes,
// colouring nothing while it does.
.ColorWriteEnable(false)
.StencilWriteMask(1)

// CSG Difference: draw only where the cutters did NOT stamp 1.
.StencilCompareMask(VK_COMPARE_OP_NOT_EQUAL, 1)

// CSG Intersection: draw only where the cutters did stamp 1.
.StencilCompareMask(VK_COMPARE_OP_EQUAL, 1)
```

The test is enabled by installing a state — there is no `StencilTest(bool)` to
leave behind or forget, because Vulkan ignores `front`/`back` while
`stencilTestEnable` is false and a pipeline whose state is silently not applied
is exactly the bug that shape invites. Both faces always get the same state;
`StencilOp(front, back)` remains for the rarer pipeline that wants them to
differ.

The C++ `PipelineBuilder` stores an optional `StencilState`; setting a stencil
operation enables stencil testing, and `CreateGraphicsPipeline` rejects stencil
state when the configured depth format has no stencil aspect. A pass may still
attach a stencil-capable view without testing it — the dynamic-rendering format
member describes the attachment, while `dynamicRenderingUnusedAttachments`
covers the unused aspect ([descriptor heap reference](pipeline/DESCRIPTOR_HEAPS.md)).

Blend presets are also builder operations (`AlphaBlend()` and
`AdditiveBlend()`); the pipeline implementation builds the attachment states
from the configured color formats and write mask.

### Descriptor Heaps (VK_EXT_descriptor_heap)

See the [heap reference](pipeline/DESCRIPTOR_HEAPS.md) for allocation,
command-stream state, and mapping APIs.

The scene binding model no longer uses descriptor sets, pools, or set layouts.
Instead the engine owns **one resource heap and one sampler heap** — plain,
device-addressable buffers created with `VK_BUFFER_USAGE_DESCRIPTOR_HEAP_BIT_EXT`
(see `Vk::HeapManager` / `Vk::DescriptorHeap` in `src/Vulkan/`):

* Descriptors are produced on the host with `vkWriteResourceDescriptorsEXT` /
  `vkWriteSamplerDescriptorsEXT` and written directly into the mapped heap
  memory (with a cache flush). They are opaque bytes — no descriptor-set
  objects are created.
* Command buffers consume the heaps after `vkCmdBindResourceHeapEXT` /
  `vkCmdBindSamplerHeapEXT`. The tail of each heap buffer is reserved for the
  implementation (`minResourceHeapReservedRange` / `minSamplerHeapReservedRange`).
* Legacy set/binding decorations in the (unchanged) Slang shaders are remapped
  onto the heaps at **pipeline creation** through
  `VkShaderDescriptorSetAndBindingMappingEXT` chains
  (`PipelineBuilder::HeapMappings` / `ComputePipelineBuilder::HeapMappings`).
  All pipeline creation uses descriptor-heap mode, and no shader changes were
  required.
* Per-draw data travels through `vkCmdPushDataEXT` (`Vk::PushData` /
  `CommandEncoder::PushDrawData`); SPIR-V push blocks read the push-data blob directly.
* `Dispatch`, `DispatchHeap`, and `DispatchHeapIndexed` use fixed logical
  domains reflected from `Dispatch.SizeX/Y/Z` (spec-constant IDs 1000-1002).
  Dynamic kernels use explicitly named `*Threads` overloads with runtime
  logical counts. Both paths reflect SPIR-V `LocalSize` from `[numthreads]` and
  derive Vulkan workgroup counts; raw groups require `DispatchGroups`.
* Named UBO / SSBO bindings are reflected from compiled SPIR-V
  (`ReflectedLayout.hpp`); push payloads are the types `utils/zshader` emits
  from Slang's reflection of `gpu_abi.slang`, and the only thing a submission
  site asserts about one is that it is byte-copyable
  (`PushConstantLayoutMatchesAll`, ShaderProgram.hpp). This leaf never sees
  `.slang` source and does not own engine type names, cluster math, or LUT bake
  policy.
* Per-draw device addresses travel through
  `VK_DESCRIPTOR_MAPPING_SOURCE_PUSH_ADDRESS_EXT`. Offsets come from
  `GpuAbi::kScenePushLayout` -- `Slang::kScenePushLayout` from the generated
  header, which `utils/zshader` derived from its reflection of
  `DescriptorHeapPushData` -- handed to the RHI's generic
  `Vk::HeapPushDataLayout` container as data.
* The bindless `globalTextures[]` array is a contiguous region of the resource
  heap pinned by a `HEAP_WITH_CONSTANT_OFFSET` mapping
  (`RenderContext::Impl::WriteTextureSlotToHeap`); instance-data texture
  indices remain unchanged.

State-model caveat: heap/push-data commands and legacy descriptor-set/push-
constant commands invalidate each other within a command buffer. The renderer
now emits only heap/push-data commands; every pass calls
`BindHeapsAndPushFrame()` at the start of its segment.

### Descriptor Bindings (heaps only)
The descriptor-set DSL (`DescriptorLayout<...>`, descriptor pools, set
layouts) has been removed: every pass now reflects its binding structure from
SPIR-V (SPIRV-Reflect in `ReflectedLayoutBuilder`), bakes it into a
`VkDescriptorSetAndBindingMappingEXT` table (`HeapBindings.hpp`), and writes
descriptors into the heaps via `HeapManager::WriteHeapParameters` /
`vkWriteResourceDescriptorsEXT`. Each pass names its descriptors as
`Vk::Slot<"name">(value)` arguments (`src/Vulkan/Pipeline/DescriptorWrites.hpp`):
every value carries the name of the shader binding it fills, resolved against the
names SPIRV-Reflect reported for that pass's set, so argument order carries no
meaning and a binding a configuration drops does not shift the ones after it.
The write allocates the pass's whole block from the frame's transient partition
and returns its base (`Vk::HeapBlockBase`), which the dispatch pushes into the
mapping's index word: descriptors are written where they are consumed, one block
per dispatch, and no pass reserves a per-frame count of variants. Bakes recorded
outside the frame loop allocate from the immediate partition inside a
`HeapManager::CreateImmediateScope()` transaction. Samplers are initialized once by
`InitHeapPassSamplers` from `Vk::SamplerSlot<"name">` values, matched by name
the same way. A sampler is a value (`Vk::Sampler`, `pipeline/Sampler.hpp`):
sixteen bytes of description -- filter, the three address modes, border colour,
compare op and the two switches packed into one state word, beside the LOD
window and the anisotropy bound -- with builders that return the new value
(`WithAddressModes`, `WithAnisotropy` raises the filter because Vulkan requires
it, `Shadow()` is the depth-comparison trio in one call). It answers behavioural
questions (`Mipmapped()`, `ClampsToBorder()`, `DepthCompare()`, `Valid()`) and
never hands a field back, so no pass can dismantle a sampler and re-make its
decision; the packing stays an implementation detail. The 80-byte
`VkSamplerCreateInfo` is synthesized on the stack by `AsCreateInfo()` only inside
`DescriptorHeap::Write`, which walks a batch of descriptions sixteen at a
time, so nothing between the call site and the extension holds a driver struct.

A name that matches nothing is skipped at runtime, which is right for a binding
a configuration dropped and wrong for a typo -- so the names are also checked
before the code links. A pass declares the modules it runs as types
(`<ShaderBindings.hpp>`: one type per cooked module, generated from the modules
by `utils/zshader` and grouped into `Vk::ShaderSet<...>` per descriptor block),
the write and sampler-init sites name
that set (`WriteHeapParameters<Shaders::Lighting>`,
`InitHeapPassSamplers<Shaders::Culling>`, `ComputeChain::Step<Shaders::BloomDown>`),
and `Vk::NamesAreDeclared` / `Vk::NamesCoverDeclarations` (ShaderProgram.hpp)
compare the names against the modules themselves at compile time in both
directions: a name no module of the set declares is a misspelling the compiler
prints with the name in it, and a declared binding the call does not spell is a
descriptor nothing writes. The generated lists are read out of the modules by
Slang's own reflection at build time (`utils/zshader` compiles each module
in-process, with the cooks' flags), and the generated `ShaderBytecode.cpp` -- the
one translation unit that `#embed`s the modules -- is bytes and `Bytes()`
accessors only: nothing decodes a cooked module to check what the generator wrote
down, because the generator's compile is the only account of those modules there
is. A binding the shader source declares and the cook strips is written through
`Vk::Unread` / `Vk::UnreadSampler` (DescriptorWrites.hpp), which says so on
purpose; and a stage, an entry point and a descriptor's set/binding number all
come from the module rather than from a second declaration beside it.
The old hand-maintained Python checker over SPIR-V text is gone: a renamed
parameter or an unwritten binding is now a build failure.

### Specialization Constants

A pass's specialization constants are a struct's fields, and the map table is
derived from them: `Vk::Specialization<T>` (`pipeline/Specialization.hpp`) walks
`T` with `Reflect::ForEachFieldInfo<T>` and records one
`VkSpecializationMapEntry` per field, in declaration order -- field N is
`constant_id` N, carrying that field's own `offsetof` and `sizeof` -- so the
ids, offsets and sizes the shader's `[[vk::constant_id(N)]]` declarations are
addressed by cannot drift from the struct the values live in. A site reads:

```cpp
struct SpecData {           // reflection.slang declares 0 and 1 in this order:
    int enableSSR = 0;      //   [[vk::constant_id(0)]] ENABLE_SSR
    int enableRTR = 0;      //   [[vk::constant_id(1)]] ENABLE_RTR
};

Vk::Specialization<SpecData> spec;
Reflect::ForEachFieldInfo<SpecData>(spec);

const std::array variants  = {SpecData {.enableSSR = 0, .enableRTR = 0}, /*...*/};
const auto       specInfos = spec.Infos(std::span {variants}); // fixed-size array of specialization infos
```

The infos point at `variants` and at the object's own entry table, so both have
to outlive the pipeline build they are handed to, as the arrays they replace
did.

An entry whose id a module does not declare is ignored by the driver, so a
module with fewer constants than `T` has fields is fine: the NoRT modules of
`lighting.slang` and `reflection.slang` are built from the same table as their
RT counterparts.

In `reflection.slang` both ids are still live, but `ENABLE_SSR` no longer
selects a screen-space raymarcher: the reflection ray is resolved with inline
`RayQuery` against the TLAS first, and `ENABLE_SSR` only enables the on-screen
`texLighting` cache for a hit that projects onto a directly visible pixel.

---

## 5. End-to-End Walkthrough

Here is a typical usage pattern for allocating a mesh, configuring a material, and submitting it to the renderer:

### Step 1: Initialize Resources (Initialization Phase)
```cpp
// 1. Create a vertex buffer
std::vector<Vertex> vertices = { ... };
BufferID vbo = renderContext.CreateVertexBuffer(std::span {vertices});

// 2. Create a material. Built-in scene pipelines are compile-time
//    GraphicsPipeline<ShaderModules, PassContract, MaterialFlags> variants;
//    five blend/depth variants are cached, while sidedness is dynamic cull
//    state. Per-material factors and texture indices remain runtime data.
MaterialBuildDesc materialDesc = {
    .doubleSided = false,
    .alphaBlend = false,
    .metallic = 1.0f,
    .roughness = 0.5f
};
materialDesc.albedoMap = renderContext.CreateTexture({width, height}, pixels).value(); // registered TextureID
Material material = renderContext.CreateMaterial(materialDesc).value();

Mesh mesh = { .vertexBuffer = vbo, .vertexCount = vertices.size() };
```

### Step 2: Record and Render (The Frame Loop)
```cpp
// 1. Process Window Events and Begin the Frame
renderContext.BeginFrame();

// 2. Set Scene View-Projection Matrices
Renderer::SetMatrices(renderContext, camera.GetViewProj(), camera.GetUnjitteredViewProj());

// 3. Populate and submit lights
Light lights[1] = { ... };
Renderer::SetLights(renderContext, lights, 1);

// 4. Submit active meshes to the dynamic draw queue
JPH::Mat44 transform = JPH::Mat44::sTranslation({0.0f, 0.0f, 0.0f});
Renderer::Draw(renderContext, material, mesh, transform, transform);

// 5. Submit UI layers
Renderer::DrawUI(renderContext, textMesh, fontAtlasTextureIndex);

// 6. Resolve, Cull, Draw, and Present
renderContext.EndFrame(); // drawQueue is automatically sorted, culled, rendered, and cleared here
```

## Presentation pacing

Each `SwapchainPresenter` owns a `PresentPacer` (`src/Vulkan/Presentation/Pacer.hpp`) that resolves one immutable
`ZHLN::PacingPolicy` at bring-up from device enablement plus surface capabilities, then paces presents accordingly:

| Policy | Present mode | Timing | Meaning |
|---|---|---|---|
| `PacedClosedLoop` | `FIFO_LATEST_READY_KHR` | `VK_EXT_present_timing` targets + feedback | Every present aims at its V-blank; feedback calibrates the next aim. |
| `AdaptiveVBlank` | `FIFO_LATEST_READY_KHR` | none | Stale queued frames are skipped at V-blank, untimed. |
| `Decoupled` | `IMMEDIATE_KHR` | none | V-sync off: uncapped benchmark mode, tearing allowed. |
| `LegacyVBlank` | `MAILBOX_KHR`, else `FIFO_KHR` | none | Classic tear-free V-blank pacing, open-loop. |

The closed loop is provisional until the first swapchain confirms it (actual present mode, timing queue, time domain);
a failure seals the presenter as `AdaptiveVBlank` instead. Rebuilds re-arm the timing state without re-resolving.
When the swapchain exposes no global time domain (a composited desktop), the loop schedules in the stage-local
clock anchored to the dequeue event: timed presents and paced simulation still engage, but the cross-stage slack
margin stays unknown and the fidelity governor stays inert.
The engine reads the pacer through `RenderContext::GetPresentTiming()` / `GetPacedDeltaTime()`:

* fixed-step simulation advances by the display-locked interval instead of the wall clock (closed loop, fixed refresh),
* input is re-pumped and re-translated just before intent (`Engine::PollLateInput`),
* the fidelity governor steps the quality preset down after 90 consecutive sub-2ms-margin frames (never up, never from
  Custom).

Headless sessions resolve `Decoupled` (vsync off) or `LegacyVBlank` with no paced timing behind them.
`ZHLN_NO_AUTO_QUALITY` disables the governor.
