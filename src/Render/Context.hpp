// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/Math/Camera.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Core/BuildMode.hpp>
#include <Zahlen/Core/ByteSink.hpp>
#include <Zahlen/Render/DeviceLostPolicy.hpp>
#include <Zahlen/Render/ValidationMode.hpp>
#include <Zahlen/Render/IDs.hpp>
#include <Core/ErrorCode.hpp>
#include <Zahlen/Core/Optional.hpp>
#include <Zahlen/Core/Reflection/Annotations.hpp>
#include <Zahlen/Core/String.hpp>
#include <Zahlen/Math/Geometry2D.hpp>
#include <Zahlen/Render/GraphicsSettings.hpp>
#include <Zahlen/Render/Meshlet.hpp>
#include <Zahlen/Render/ParticleEmitter.hpp>
#include <Zahlen/Render/CapturedFrame.hpp>
#include <Zahlen/Render/FrameData.hpp>
#include <Zahlen/Render/FrameResult.hpp>
#include <Render/FrameScope.hpp>
#include <unordered_map>
#include <Render/JointRangeAllocator.hpp>
#include <Render/Material.hpp>
#include <Render/Mesh.hpp>
#include <Render/VirtualResources.hpp>
#include <Zahlen/Render/Info.hpp>
#include <Zahlen/Render/PipelineStats.hpp>
#include <Zahlen/Render/PresentTiming.hpp>
#include <Render/SceneData.hpp>
#include <Zahlen/Render/Types.hpp>
#include <Zahlen/Render/View.hpp>
#include <Zahlen/Render/Vertex.hpp>
#include <Zahlen/GUI/Data.hpp>
#include <array>
#include <atomic>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <type_traits>
#include <vector>
#include <Render/Outcome.hpp>

// Camera is the public ZHLN::Camera the frame is built from; PresentationTarget
// is the window's swapchain owner. Neither belongs to the renderer.
namespace ZHLN {
struct Camera;
class PresentationTarget;
} // namespace ZHLN

namespace ZHLN::Renderer {

enum class TextureDataError : uint8_t {
    InvalidPixels ZHLN_ANNOTATION(ZHLN::Description<"Texture pixels do not match the nonzero extent and format"> {}) = 1,
    UnsupportedFormat ZHLN_ANNOTATION(ZHLN::Description<"Texture format is not supported by this upload path"> {})   = 2,
};

class PipelineStatsCapture;

struct Device;
struct SceneBindings;
struct ResourceStore;
struct PresentationState;
struct FrameExecution;
struct TargetKey;
struct FeatureBank;

struct EnvironmentRadianceDesc {
    std::span<const float>                rgba;
    std::span<const float>                lightingRgba;
    std::span<const std::array<float, 3>> diffuseSH;
    Extent2D                              extent {};
    uint64_t                              contentHash  = 0;
    bool                                  renderSkybox = false;
};

// Everything the renderer needs out of the engine's configuration, and nothing
// else. KernelSession builds this from EngineConfig the same way it builds
// AudioConfig, so no render TU can reach the engine's window, physics, logging
// or frame-pacing knobs -- while EngineConfig, COM::RenderConfig and every
// CLI::Parser flag keep their shape.
struct Config {
    // Driver-visible instance metadata (VkApplicationInfo).
    String64 appName {"Zahlen Engine"};
    bool     vsync = true;
    // Mirrored by Vk::ValidationMode: the renderer casts, it never translates.
    ValidationMode   validationMode   = ValidationMode::On;
    DeviceLostPolicy deviceLostPolicy = DeviceLostPolicy::Recover;
    // A device (or ZHLN_NO_MESH_SHADING) may still refuse mesh-shader pipelines.
    bool enableMeshShading = true;
    // VK_KHR_pipeline_binary is only a cache; false skips the global-key query
    // and every store lookup.
    bool enablePipelineBinaries = true;
    // Non-owning: the bytes must outlive Create().
    std::span<const uint8_t> initialPipelineBinaryData;
    // Where a VK_EXT_device_fault vendor binary goes. Null reports the fault on
    // stderr and drops the binary.
    ByteSink crashDumpSink     = nullptr;
    void*    crashDumpSinkUser = nullptr;
};

class Context {
  private:
    struct PrivateToken {
        explicit PrivateToken() = default;
    };

  public:
    void SubmitUI(WindowID window, const UIDrawData& data, bool append = false);
    [[nodiscard]] auto HasSubmittedUI(WindowID window) const noexcept -> bool;
    void ClearSubmittedUI() noexcept;

    Context(
        PrivateToken                 token,
        std::unique_ptr<Device>            device,
        std::unique_ptr<SceneBindings>     bindings,
        std::unique_ptr<ResourceStore>     resources,
        std::unique_ptr<PresentationState> presentation,
        std::unique_ptr<FrameExecution>    frame,
        std::unique_ptr<FeatureBank>       features
    ) noexcept;
    ~Context();

    // False once the renderer has been released (Destroy(), ReleaseDevice()): the
    // renderer is gone, and every other method here has a live renderer as its
    // precondition. Both backends answer the same way -- the Vulkan one by having
    // released and reset its subsystems, the null one by never holding any -- so a
    // host that keys its teardown off this reads one contract.
    [[nodiscard]] explicit operator bool() const noexcept {
        return _device != nullptr && !_released;
    }

    // Explicit teardown: drains the device and dumps a pending fault report, then
    // releases everything through ReleaseDevice(). The destructor always calls it, so
    // hosts may call it early to release GPU resources: a repeat call is a no-op, and
    // the renderer's state is destroyed here, in order, rather than whenever the
    // Context itself is finally freed. The object is inert afterwards -- the
    // renderer is gone, not merely drained -- and reports false.
    void Destroy() noexcept;

    // The release half of Destroy(): destinations, per-window presentation state and
    // every remaining vkDestroy*. When `drainDevice` is false (the default, used by
    // recovery and dead-device teardown), every ring buffer, command ring, and
    // staging work handle skips blocking waits before destruction.
    // Nothing is logged; the move is the flag, so a repeat call does nothing.
    void ReleaseDevice(bool drainDevice = false) noexcept;

    // Named IsLost() rather than IsDeviceLost() so it does not hide the
    // namespace-scope ZHLN::Renderer::IsDeviceLost(ErrorCode) predicate inside
    // Context member functions.
    [[nodiscard]] auto IsLost() const noexcept -> bool {
        return _deviceLost.load(std::memory_order_acquire);
    }
    // Latches the inert device-lost state so frame-boundary calls fail fast and
    // teardown skips GPU waits.
    void MarkDeviceLost() noexcept;

    // Write the device's fault report to the crash-dump path, if it has one and crash
    // dumps are enabled; a no-op otherwise, and a no-op after release. This is not
    // "reporting a loss" -- it is the only record of *why* the device died, and it can
    // only be taken while the dying device still exists, so recovery asks for it
    // before releasing instead of waiting for a teardown that follows.
    void DumpDeviceFaultReport() noexcept;

    // The captured GPU pipeline binaries as raw bytes, for the host to
    // persist however it likes (disk, VFS, embedded blob). The renderer
    // never touches storage itself and owns no pipeline cache handle.
    // Empty when pipeline binaries are unavailable on this device; call
    // before Destroy() -- after teardown there is nothing left to extract.
    [[nodiscard]] std::vector<uint8_t> GetPipelineBinaryData() const noexcept;

    Context(const Context&)                    = delete;
    auto operator=(const Context&) -> Context& = delete;

    // `requestedExtent` is the window/offscreen size the host asked for; it is
    // only consulted when the target cannot report an extent of its own. Zero
    // means "pick a default".
    [[nodiscard]] static std::expected<std::unique_ptr<Context>, ErrorCode>
        Create(PresentationTarget& target, const Config& cfg, Extent2D requestedExtent = {}) noexcept;

    [[nodiscard]] std::optional<Extent2D> GetFramebufferSize() const;

    // Empty optional = skipped (minimized). A FrameScope = this frame is open.
    [[nodiscard]] FrameOutcome<FrameScope> BeginFrame() noexcept;

    void SetResolution(Extent2D resolution);

    using ViewportRect = ZHLN::ViewportRect;

    void                       SetViewport(const ViewportRect& rect) noexcept;
    [[nodiscard]] ViewportRect GetViewport() const noexcept;
    [[nodiscard]] float        GetViewportAspect() const noexcept;
    [[nodiscard]] RenderInfo   GetInfo() const noexcept;
    [[nodiscard]] uint32_t     GetFrameIndex() const noexcept;
    [[nodiscard]] uint64_t     GetFrameSerial() const noexcept;

    [[nodiscard]] std::optional<float> GetPacedDeltaTime() const noexcept;
    [[nodiscard]] PresentTimingMetrics GetPresentTiming() const noexcept;

    [[nodiscard]] std::optional<Material> GetGPUMaterial(MaterialID id) const noexcept;
    // Materials stay keyed: appearance is a value the device deduplicates, and
    // a material handle is a lifetime the device owns. Geometry does not, so
    // there is no mesh door here at all.
    void RegisterGPUMaterial(MaterialID id, Material mat) noexcept;
    // Increments the material slot's refCount.
    void RetainGPUMaterial(MaterialID id) noexcept;
    // Retire a registered material's pipelines when the scene no longer uses it.
    void UnregisterGPUMaterial(MaterialID id) noexcept;
    [[nodiscard]] auto CreateBuffer(Render::Buffer desc) -> BufferID;

    // Usage is an NTTP so Index can reject non-integer element types at compile time.
    // (A runtime `if (usage == Index) static_assert` would fire for every T.)
    template <BufferUsage Usage, std::ranges::contiguous_range R>
        requires std::is_trivially_copyable_v<std::ranges::range_value_t<R>>
    [[nodiscard]] auto CreateBuffer(const R& elements) -> BufferID {
        using T = std::remove_cv_t<std::ranges::range_value_t<R>>;
        if constexpr (Usage == BufferUsage::Index) {
            static_assert(ValidIndexType<T>, "Index buffers must use uint16_t or uint32_t elements.");
        }
        const auto view = std::span {std::ranges::data(elements), std::ranges::size(elements)};
        return CreateBuffer(
            Render::Buffer {
                .usage  = Usage,
                .data   = std::as_bytes(view),
                .stride = static_cast<uint32_t>(sizeof(T)),
            }
        );
    }

    template <BufferUsage Usage, typename T = std::byte>
    [[nodiscard]] auto CreateBuffer(size_t elementCount) -> BufferID {
        return CreateBuffer(
            Render::Buffer {
                .usage  = Usage,
                .size   = elementCount * sizeof(T),
                .stride = static_cast<uint32_t>(sizeof(T)),
            }
        );
    }

    [[nodiscard]] auto CreateMeshletBuffer(std::span<const Render::Meshlet> meshlets) -> BufferID;
    [[nodiscard]] auto UploadMeshlets(const MeshletBuildResult& built) -> MeshletStreams;

    void               RetainBuffer(BufferID handle) noexcept;
    void               DestroyBuffer(BufferID handle);
    [[nodiscard]] auto UpdateBuffer(BufferID handle, std::span<const std::byte> bytes) noexcept -> std::expected<void, ErrorCode>;

    template <std::ranges::contiguous_range R>
        requires std::is_trivially_copyable_v<std::ranges::range_value_t<R>> &&
                 (!std::same_as<std::remove_cvref_t<R>, std::span<const std::byte>>)
    [[nodiscard]] auto UpdateBuffer(BufferID handle, const R& elements) noexcept -> std::expected<void, ErrorCode> {
        const auto view = std::span {std::ranges::data(elements), std::ranges::size(elements)};
        return UpdateBuffer(handle, std::as_bytes(view));
    }
    [[nodiscard]] std::expected<Material, ErrorCode> CreateMaterial(const MaterialBuildDesc& desc);

    [[nodiscard]] auto AcquireTarget(const PresentationTarget& target) noexcept -> FrameOutcome<FrameTarget>;

    [[nodiscard]] std::optional<FrameTarget> GetAcquiredTarget(const PresentationTarget& target) noexcept;

    [[nodiscard]] auto ReleaseTarget(const PresentationTarget& target) noexcept -> std::expected<void, ErrorCode>;

    // Supported formats: TextureFormat::RGBA8_UNorm (SDR) and TextureFormat::RGBA16F (HDR).
    [[nodiscard]] auto CreateRenderTexture(Extent2D extent, TextureFormat format = TextureFormat::RGBA8_UNorm)
        -> std::expected<TextureID, ErrorCode>;
    void DestroyRenderTexture(TextureID handle) noexcept;

    // TextureIDs are the only texture identity outside the renderer.
    // The descriptor index a handle maps to is draw-submission business and
    // stays inside; nothing out here can ask for it.

    // Each upload allocates a fresh handle; release it with UnloadTexture.
    // String-keyed deduplication lives above the device in COM::ITextureCache.
    // Argument order mirrors IGraphicsDevice::CreateTexture: (extent, pixels, format, mips).
    [[nodiscard]] auto CreateTexture(
        Extent2D                   extent,
        std::span<const std::byte> pixels,
        TextureFormat              format = TextureFormat::RGBA8_SRGB,
        MipMode                    mips   = MipMode::Generate
    ) -> std::expected<TextureID, ErrorCode>;
    template <std::ranges::contiguous_range R>
        requires TexturePixelElement<std::ranges::range_value_t<R>> &&
                 (!std::same_as<std::remove_cvref_t<R>, std::span<const std::byte>>)
    [[nodiscard]] auto CreateTexture(
        Extent2D      extent,
        const R&      pixels,
        TextureFormat format = DefaultTextureFormat<std::ranges::range_value_t<R>>(),
        MipMode       mips   = MipMode::Generate
    ) -> std::expected<TextureID, ErrorCode> {
        using Elem = std::remove_cv_t<std::ranges::range_value_t<R>>;
        if (!TextureElementMatchesFormat<Elem>(format)) {
            return std::unexpected(TextureDataError::InvalidPixels);
        }
        const auto view = std::span {std::ranges::data(pixels), std::ranges::size(pixels)};
        return CreateTexture(extent, std::as_bytes(view), format, mips);
    }
    template <std::ranges::contiguous_range R>
        requires TexturePixelElement<std::ranges::range_value_t<R>> &&
                 (!std::same_as<std::remove_cvref_t<R>, std::span<const std::byte>>)
    [[nodiscard]] auto CreateTexture(Extent2D extent, const R& pixels, MipMode mips)
        -> std::expected<TextureID, ErrorCode> {
        return CreateTexture(extent, pixels, DefaultTextureFormat<std::ranges::range_value_t<R>>(), mips);
    }
    [[nodiscard]] auto CreateTextureCube(std::array<std::span<const std::byte>, 6> faces, uint32_t faceSize) -> std::expected<TextureID, ErrorCode>;
    void RetainTexture(TextureID handle) noexcept;
    void UnloadTexture(TextureID handle);

    // Validates against this renderer's own joint buffers; no caller-side
    // palette bound check is needed (or permitted to duplicate it).
    [[nodiscard]] auto UpdateJointMatrices(uint32_t offset, std::span<const ZHLN::Mat4x4> matrices) -> RenderResult;
    // GPU joint palette, owned by this renderer (see JointRangeAllocator).
    [[nodiscard]] auto AllocateJoints(uint32_t count) noexcept -> uint32_t;
    [[nodiscard]] auto RetainJoints(uint32_t offset) noexcept -> bool;
    void               FreeJoints(uint32_t offset, uint32_t count) noexcept;
    // Device-lost transfer: KernelSession extracts live virtualized resource
    // state from the outgoing Context and adopts it into the replacement
    // so BufferID, TextureID, MaterialID, morph/joint offsets, settings,
    // viewport, and environment radiance survive recreation unchanged.
    [[nodiscard]] auto ExtractVirtualResources() noexcept -> VirtualResourceState;
    [[nodiscard]] auto AdoptVirtualResources(VirtualResourceState state) noexcept -> std::expected<void, ErrorCode>;
    // BeginFrame hook (renderer-internal): resets retiring ranges in the
    // now-GPU-idle CurrentJointBuffer and promotes fully cleared ranges.
    void               ClearRetiringJointRanges() noexcept;
    // Morph deltas are tightly packed float4s; the count is derived from the span.
    uint32_t AllocateMorphDeltas(std::span<const float> deltas);
    // Retires a previously allocated morph delta range back to the palette so
    // it can be reused by a later AllocateMorphDeltas. Safe to call once per
    // allocation; out-of-range or zero counts are ignored.
    void FreeMorphDeltas(uint32_t offset, uint32_t count) noexcept;


    [[nodiscard]] PipelineStatsCapture CapturePipelineStats() noexcept;

    RenderResult BuildBufferBLAS(BufferID positions, uint32_t vertexCount, BufferID indices, uint32_t indexCount) noexcept;
    RenderResult BuildMeshBLAS(Mesh& mesh) noexcept;

    [[nodiscard]] std::expected<void, ErrorCode> SetShadowResolution(uint32_t resolution);
    [[nodiscard]] auto                           ProvokeDeviceLost() -> std::expected<void, ErrorCode>;

    // A captured frame: the pixels of the last completed frame, in memory. The
    // renderer writes nothing and names no format -- encoding is the caller's
    // (<Netpbm/Encoder.hpp> if it wants a PPM or a PAM) and so is the file itself.
    [[nodiscard]] std::expected<CapturedFrame, ErrorCode> CaptureFrame() noexcept;

    [[nodiscard]] std::expected<void, ErrorCode> SetEnvironmentRadiance(const EnvironmentRadianceDesc& desc) noexcept;
    [[nodiscard]] bool                           HasEnvironmentRadiance() const noexcept;

    void ClearDrawQueues() noexcept;

    void ApplySettings(GraphicsSettings newSettings) noexcept;

    [[nodiscard]] const GraphicsSettings& GetSettings() const noexcept;

    void SetGISettings(GISettings settings) noexcept;
    void SetAAState(AAState state);
    void Draw(const Material& material, const Mesh& mesh, const DrawParams& params) noexcept;
    void DrawCSG(const Material& eyeMaterial, const Mesh& eyeMesh, const CSGDrawParams& params) noexcept;
    void DrawDecal(const DecalParams& params) noexcept;

  private:
    friend class FrameScope;
    // The FrameTarget boundary: Context is the one friend FrameTarget names,
    // so minting/unpacking the public capability lives here and
    // PresentationState traffics in TargetKey instead.
    [[nodiscard]] static auto MakeFrameTarget(const TargetKey& key) noexcept -> FrameTarget;
    [[nodiscard]] static auto UnpackFrameTarget(const FrameTarget& target) noexcept -> TargetKey;
    auto RenderSubmittedUI(WindowID window, const FrameTarget& target) noexcept -> FrameOutcome<FrameSkipped>;
    void               SubmitParticleEmitter(uint64_t emitterId, uint32_t maxParticles, const Particles::Emitter& desc, TextureID texture, bool additive);
    void SubmitMeshParticleEmitter(uint64_t emitterId, uint32_t maxParticles, const Particles::MeshEmitter& desc, const MeshBuffers& mesh, MaterialID mat);
    void               DrawBillboards(TextureID texture, std::span<const BillboardQuad> billboards, bool additive);
    [[nodiscard]] auto DispatchSimulations(float dt) noexcept -> RenderResult;
    [[nodiscard]] auto PrepareScene(
        const Camera& cam, const FrameData& frame, const ZHLN::Mat4x4& shadowProjView, std::span<const Render::Light> lights, float dt
    ) noexcept -> std::expected<uint64_t, ErrorCode>;
    void ApplySimulationData(const SceneData& scene) noexcept;
    void ApplyDrawData(const SceneData& scene) noexcept;
    [[nodiscard]] auto                            RenderScene(const SceneView& view, const GraphicsSettings& settings) noexcept -> FrameOutcome<FrameSkipped>;
    [[nodiscard]] auto                            RenderUI(const UIView& view, UIDrawData uiData) noexcept -> FrameOutcome<FrameSkipped>;
    [[nodiscard]] FrameOutcome<PresentSuboptimal> EndFrame() noexcept;
    void                                          AbortFrame() noexcept;
    /// Queues one frame of debug geometry: positions and surfaces of equal length.
    /// The vertex data lives in a buffer this context owns, so it is drawn by
    /// address and never passes through a BufferID or the caller's buffer table.
    void DrawDebugTriangles(std::span<const VertexPosition> positions, std::span<const VertexSurface> surfaces, const Material& material) noexcept;

    [[nodiscard]] auto IsInert() const noexcept -> bool {
        return _device == nullptr || _released || _deviceLost.load(std::memory_order_acquire);
    }
    // Under DeviceLostPolicy::Terminate, latches device loss and flushes the fault
    // report once when a frame-boundary call (or ProvokeDeviceLost) reports a loss.
    void NoteError(ErrorCode code) noexcept;

    // The six subsystems, in strict dependency order: each one is constructed
    // against the references of the ones declared above it and reset in the
    // reverse order by ReleaseDevice(), so _device -- declared first and
    // destroyed last -- outlives everything that stores a reference to it.
    std::unique_ptr<Device>            _device;
    std::unique_ptr<SceneBindings>     _bindings;
    std::unique_ptr<ResourceStore>     _resources;
    std::unique_ptr<PresentationState> _presentation;
    std::unique_ptr<FrameExecution>    _frame;
    std::unique_ptr<FeatureBank>       _features;
    // Set by whichever backend's ReleaseDevice() ran, before the subsystems
    // reset, so "released" cannot be read off _device alone while teardown
    // is still running.
    bool              _released         = false;
    std::atomic<bool> _deviceLost {false};
    std::atomic_flag  _faultReported {};
    DeviceLostPolicy  _deviceLostPolicy = DeviceLostPolicy::Recover;
    String64          _cachedRendererName {};
    String256         _cachedGpuName {};
    RenderInfo        _cachedInfo {};
    GraphicsSettings  _cachedSettings {};
};

class PipelineStatsCapture {
  public:
    PipelineStatsCapture() noexcept = default;
    PipelineStatsCapture(PipelineStatsCapture&& other) noexcept;
    auto operator=(PipelineStatsCapture&& other) noexcept -> PipelineStatsCapture&;
    ~PipelineStatsCapture() noexcept;

    PipelineStatsCapture(const PipelineStatsCapture&)                    = delete;
    auto operator=(const PipelineStatsCapture&) -> PipelineStatsCapture& = delete;

    explicit operator bool() const noexcept {
        return _device != nullptr;
    }

    [[nodiscard]] GpuPipelineCounters Consume() noexcept;

  private:
    friend class Context;
    explicit PipelineStatsCapture(Device* device) noexcept: _device(device) {
    }

    Device* _device = nullptr;
};

} // namespace ZHLN::Renderer
