// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <Zahlen/Math/Camera.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Core/BuildMode.hpp>
#include <Zahlen/Core/ByteSink.hpp>
#include <Zahlen/Render/ValidationMode.hpp>
#include <Zahlen/Asset/AssetID.hpp>
#include <Zahlen/Render/RenderIDs.hpp>
#include <core/ErrorCode.hpp>
#include <Zahlen/Core/Optional.hpp>
#include <Zahlen/Core/String.hpp>
#include <Zahlen/Math/Geometry2D.hpp>
#include <Zahlen/Render/GraphicsSettings.hpp>
#include <Zahlen/Render/Meshlet.hpp>
#include <Zahlen/Render/ParticleEmitterDesc.hpp>
#include <Zahlen/Render/CapturedFrame.hpp>
#include <Zahlen/Render/FrameData.hpp>
#include <Zahlen/Render/FrameResult.hpp>
#include <render/FrameScope.hpp>
#include <render/JointRangeAllocator.hpp>
#include <render/Material.hpp>
#include <render/Mesh.hpp>
#include <Zahlen/Render/Info.hpp>
#include <Zahlen/Render/PipelineStats.hpp>
#include <Zahlen/Render/PresentTiming.hpp>
#include <render/SceneData.hpp>
#include <Zahlen/Render/Types.hpp>
#include <Zahlen/Render/View.hpp>
#include <Zahlen/Render/Vertex.hpp>
#include <Zahlen/GUI/UIData.hpp>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <vector>
#include <render/RenderOutcome.hpp>

// Camera is the public ZHLN::Camera the frame is built from; PresentationTarget
// is the window's swapchain owner. Neither belongs to the renderer.
namespace ZHLN {
struct Camera;
class PresentationTarget;
} // namespace ZHLN

namespace ZHLN::Renderer {

class PipelineStatsCapture;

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
// ConfigCli flag keep their shape.
struct RendererConfig {
    // Driver-visible instance metadata (VkApplicationInfo).
    String64 appName {"Zahlen Engine"};
    bool     vsync = true;
    // Mirrored by Vk::ValidationMode: the renderer casts, it never translates.
    ValidationMode validationMode = ValidationMode::On;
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

class RenderContext {
  private:
    struct PrivateToken {
        explicit PrivateToken() = default;
    };

  public:
    void SubmitUI(WindowID window, const UIDrawData& data, bool append = false);
    [[nodiscard]] auto HasSubmittedUI(WindowID window) const noexcept -> bool;
    void ClearSubmittedUI() noexcept;

    struct Impl;
    RenderContext(PrivateToken, std::unique_ptr<Impl> impl) noexcept;
    ~RenderContext();

    // False once the renderer has been released (Destroy(), ReleaseDevice()): the
    // renderer is gone, and every other method here has a live renderer as its
    // precondition. Both backends answer the same way -- the Vulkan one by having
    // moved its implementation out, the null one by having cleared its state in
    // place -- so a host that keys its teardown off this reads one contract.
    [[nodiscard]] explicit operator bool() const noexcept {
        return _impl != nullptr && !_released;
    }

    // Explicit teardown: drains the device and dumps a pending fault report, then
    // releases everything through ReleaseDevice(). The destructor always calls it, so
    // hosts may call it early to release GPU resources: a repeat call is a no-op, and
    // the renderer's state is destroyed here, in order, rather than whenever the
    // RenderContext itself is finally freed. The object is inert afterwards -- the
    // renderer is gone, not merely drained -- and reports false.
    void Destroy() noexcept;

    // The release half of Destroy(): destinations, per-window presentation state and
    // every remaining vkDestroy*, with no idle drain and no fault report. For callers
    // that already know why the device is going away -- recovery, which is running
    // *because* of the loss, or a context that is simply going out of scope. Nothing
    // is logged; the move is the flag, so a repeat call does nothing.
    void ReleaseDevice() noexcept;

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

    RenderContext(const RenderContext&)                    = delete;
    auto operator=(const RenderContext&) -> RenderContext& = delete;

    // `requestedExtent` is the window/offscreen size the host asked for; it is
    // only consulted when the target cannot report an extent of its own. Zero
    // means "pick a default".
    [[nodiscard]] static std::expected<std::unique_ptr<RenderContext>, ErrorCode>
        Create(PresentationTarget& target, const RendererConfig& cfg, Extent2D requestedExtent = {}) noexcept;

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

    [[nodiscard]] std::optional<float> GetPacedDeltaTime() const noexcept;
    [[nodiscard]] PresentTimingMetrics GetPresentTiming() const noexcept;

    [[nodiscard]] MeshID                CreateMeshID(Mesh mesh) noexcept;
    [[nodiscard]] std::optional<Mesh>   ResolveMeshID(MeshID id) const noexcept;
    [[nodiscard]] std::optional<MeshID> GetGPUMeshID(AssetID id) const noexcept;
    [[nodiscard]] bool                  RegisterGPUMeshID(AssetID id, MeshID meshId) noexcept;
    void                                DestroyMeshID(MeshID id) noexcept;
    void                                SetMeshVertexCount(MeshID id, uint32_t vertexCount) noexcept;

    [[nodiscard]] std::optional<Mesh>     GetGPUMesh(AssetID id) const noexcept;
    [[nodiscard]] std::optional<Material> GetGPUMaterial(MaterialID id) const noexcept;
    // Non-owning lookup: registration never transfers buffer ownership.
    // Unregister before releasing the buffers; a cache clear only drops lookups.
    void RegisterGPUMesh(AssetID id, Mesh mesh) noexcept;
    void UnregisterGPUMesh(AssetID id) noexcept;
    // Release all buffers referenced by one mesh (but not its registration).
    void DestroyMesh(const Mesh& mesh) noexcept;
    void RegisterGPUMaterial(MaterialID id, Material mat) noexcept;
    // Retire a registered material's pipelines when the scene no longer uses it.
    void UnregisterGPUMaterial(MaterialID id) noexcept;
    // Drops mesh lookups (not their caller-owned buffers), materials, and textures.
    void ClearGPUCaches() noexcept;

    [[nodiscard]] auto CreateBuffer(BufferDesc desc) -> BufferID;

    // Usage is an NTTP so Index can reject non-integer element types at compile time.
    // (A runtime `if (usage == Index) static_assert` would fire for every T.)
    template <BufferUsage Usage, typename T, size_t SpanExtent>
        requires std::is_trivially_copyable_v<T>
    [[nodiscard]] auto CreateBuffer(std::span<T, SpanExtent> elements) -> BufferID {
        if constexpr (Usage == BufferUsage::Index) {
            static_assert(ValidIndexType<T>, "Index buffers must use uint16_t or uint32_t elements.");
        }
        return CreateBuffer(
            BufferDesc {
                .usage  = Usage,
                .data   = std::as_bytes(elements),
                .stride = static_cast<uint32_t>(sizeof(T)),
            }
        );
    }

    template <BufferUsage Usage, typename T = std::byte>
    [[nodiscard]] auto CreateBuffer(size_t elementCount) -> BufferID {
        return CreateBuffer(
            BufferDesc {
                .usage  = Usage,
                .size   = elementCount * sizeof(T),
                .stride = static_cast<uint32_t>(sizeof(T)),
            }
        );
    }

    [[nodiscard]] auto CreateMeshletBuffer(std::span<const MeshletDesc> meshlets) -> BufferID;
    [[nodiscard]] auto UploadMeshlets(const MeshletBuildResult& built) -> MeshletStreams;

    void DestroyBuffer(BufferID handle);
    [[nodiscard]] auto UpdateBuffer(BufferID handle, std::span<const std::byte> bytes) noexcept -> std::expected<void, ErrorCode>;

    template <typename T, size_t SpanExtent>
        requires std::is_trivially_copyable_v<T>
    [[nodiscard]] auto UpdateBuffer(BufferID handle, std::span<T, SpanExtent> elements) noexcept -> std::expected<void, ErrorCode> {
        return UpdateBuffer(handle, std::span<const std::byte> {std::as_bytes(elements)});
    }
    [[nodiscard]] std::expected<Material, ErrorCode> CreateMaterial(const MaterialBuildDesc& desc);

    [[nodiscard]] auto AcquireTarget(const PresentationTarget& target) noexcept -> FrameOutcome<FrameTarget>;

    [[nodiscard]] std::optional<FrameTarget> GetAcquiredTarget(const PresentationTarget& target) noexcept;

    [[nodiscard]] auto ReleaseTarget(const PresentationTarget& target) noexcept -> std::expected<void, ErrorCode>;

    [[nodiscard]] auto CreateRenderTexture(uint32_t width, uint32_t height, bool hdr = false) -> std::expected<TextureID, ErrorCode>;
    void               DestroyRenderTexture(TextureID handle) noexcept;

    // TextureIDs are the only texture identity outside the renderer.
    // The descriptor index a handle maps to is draw-submission business and
    // stays inside; nothing out here can ask for it.

    // Unnamed uploads each get a fresh handle; release it with UnloadTexture.
    [[nodiscard]] auto CreateTexture(std::span<const std::byte> rgba, Extent2D extent, bool isSRGB = true) -> std::expected<TextureID, ErrorCode>;
    // A name gives repeat uploads a stable identity and deduplicates identical pixels.
    [[nodiscard]] auto
        CreateTexture(std::string_view name, std::span<const std::byte> rgba, Extent2D extent, bool isSRGB = true, bool generateMips = true) -> std::expected<TextureID, ErrorCode>;
    [[nodiscard]] auto CreateTextureCube(std::array<std::span<const std::byte>, 6> faces, uint32_t faceSize) -> std::expected<TextureID, ErrorCode>;
    // Linear RGBA16F upload for authored radiance fields such as Source VRAD.
    // Mip generation is opt-in because most initial imported lightmaps use
    // exact luxel filtering with atlas gutters at mip zero.
    [[nodiscard]] auto CreateTextureHDR(
        std::string_view name, std::span<const std::byte> rgba16f, Extent2D extent, bool generateMips = false
    ) -> std::expected<TextureID, ErrorCode>;
    template <typename T, size_t SpanExtent>
        requires std::is_trivially_copyable_v<T>
    [[nodiscard]] auto CreateTexture(std::span<T, SpanExtent> pixels, Extent2D extent, bool isSRGB = true) -> std::expected<TextureID, ErrorCode> {
        return CreateTexture(std::span<const std::byte> {std::as_bytes(pixels)}, extent, isSRGB);
    }
    template <typename T, size_t SpanExtent>
        requires std::is_trivially_copyable_v<T>
    [[nodiscard]] auto
        CreateTexture(std::string_view name, std::span<T, SpanExtent> pixels, Extent2D extent, bool isSRGB = true) -> std::expected<TextureID, ErrorCode> {
        return CreateTexture(name, std::span<const std::byte> {std::as_bytes(pixels)}, extent, isSRGB);
    }
    void UnloadTexture(TextureID handle);

    template <typename Func>
        requires std::invocable<Func&, std::span<uint32_t>>
    [[nodiscard]] auto CreateTextureProcedural(Extent2D extent, bool isSRGB, Func&& callback) -> std::expected<TextureID, ErrorCode> {
        std::vector<uint32_t> pixels(static_cast<size_t>(extent.width) * extent.height);
        std::forward<Func>(callback)(std::span<uint32_t> {pixels});
        return CreateTexture(std::span {pixels}, extent, isSRGB);
    }

    // Validates against this renderer's own joint buffers; no caller-side
    // palette bound check is needed (or permitted to duplicate it).
    [[nodiscard]] auto UpdateJointMatrices(uint32_t offset, std::span<const ZHLN::Mat4x4> matrices) -> RenderResult;
    // GPU joint palette, owned by this renderer (see JointRangeAllocator).
    [[nodiscard]] auto AllocateJoints(uint32_t count) noexcept -> uint32_t;
    [[nodiscard]] auto RetainJoints(uint32_t offset) noexcept -> bool;
    void               FreeJoints(uint32_t offset, uint32_t count) noexcept;
    // Device-lost transfer: KernelSession moves allocator state across
    // RenderContext recreation so jointOffset values survive it.
    [[nodiscard]] auto ExtractJointAllocator() noexcept -> JointRangeAllocator;
    void               AdoptJointAllocator(JointRangeAllocator allocator) noexcept;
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

    RenderResult BuildMeshBLAS(Mesh& mesh) noexcept;
    RenderResult BuildMeshBLAS(MeshID id) noexcept;

    [[nodiscard]] std::expected<void, ErrorCode> SetShadowResolution(uint32_t resolution);
    [[nodiscard]] auto                           ProvokeDeviceLost() -> std::expected<void, ErrorCode>;

    [[nodiscard]] auto
        BakeProceduralTexture(uint32_t width, uint32_t height, uint32_t variantIdx, float scale, float randomness) -> std::expected<TextureID, ErrorCode>;
    [[nodiscard]] TextureID CreateProceduralTexture(std::string_view name, Extent2D extent, std::span<const uint32_t> pixels, bool isSRGB = true, bool generateMips = true);

    // A captured frame: the pixels of the last completed frame, in memory, plus
    // the statistics a caller would otherwise compute by parsing the file it
    // asked to be written. The renderer writes nothing and names no format --
    // encoding is the caller's (<netpbm/PpmEncoder.hpp> if it wants a PPM or a
    // PAM) and so is the file itself.
    [[nodiscard]] std::expected<CapturedFrame, ErrorCode> CaptureFrame() noexcept;

    [[nodiscard]] std::expected<void, ErrorCode> SetEnvironmentRadiance(const EnvironmentRadianceDesc& desc) noexcept;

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
    auto RenderSubmittedUI(WindowID window, const FrameTarget& target) noexcept -> FrameOutcome<FrameSkipped>;
    void               SubmitParticleEmitter(uint64_t emitterId, uint32_t maxParticles, const ParticleEmitterDesc& desc, TextureID texture, bool additive);
    void               SubmitMeshParticleEmitter(uint64_t emitterId, uint32_t maxParticles, const MeshParticleEmitterDesc& desc, AssetID mesh, MaterialID mat);
    void               DrawBillboards(TextureID texture, std::span<const BillboardQuad> billboards, bool additive);
    [[nodiscard]] auto DispatchSimulations(float dt) noexcept -> RenderResult;
    void SetFrameData(const Camera& cam, const FrameData& frame, const ZHLN::Mat4x4& shadowProjView, std::span<const LightDesc> lights, float dt) noexcept;
    void ApplySimulationData(const SceneData& scene) noexcept;
    void ApplyDrawData(const SceneData& scene) noexcept;
    [[nodiscard]] auto                            RenderScene(const SceneView& view, const GraphicsSettings& settings) noexcept -> FrameOutcome<FrameSkipped>;
    [[nodiscard]] auto                            RenderUI(const UIView& view, UIDrawData uiData) noexcept -> FrameOutcome<FrameSkipped>;
    [[nodiscard]] FrameOutcome<PresentSuboptimal> EndFrame() noexcept;
    void                                          AbortFrame() noexcept;
    void DrawDebugTriangles(std::span<const VertexPosition> positions, std::span<const VertexSurface> surfaces, const Material& material) noexcept;

    std::unique_ptr<Impl> _impl;
    // Set by whichever backend's ReleaseDevice() ran. The null backend keeps its
    // (now empty) implementation alive -- it has no device to tear down and a
    // host polling a torn-down headless context must not dereference nullptr --
    // so "released" cannot be read off _impl alone.
    bool _released = false;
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
        return _impl != nullptr;
    }

    [[nodiscard]] GpuPipelineCounters Consume() noexcept;

  private:
    friend class RenderContext;
    explicit PipelineStatsCapture(RenderContext::Impl* impl) noexcept: _impl(impl) {
    }

    RenderContext::Impl* _impl = nullptr;
};

} // namespace ZHLN::Renderer
