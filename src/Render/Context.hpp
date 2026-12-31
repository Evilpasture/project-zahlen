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
#include <Render/Features/TransientDraw.hpp>
#include <Render/SceneData.hpp>
#include <Zahlen/Render/Types.hpp>
#include <Zahlen/Render/View.hpp>
#include <Zahlen/Render/ImmediateDrawTypes.hpp>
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

struct Diagnostics;
struct Device;
struct Session;
struct TargetKey;

struct EnvironmentRadianceDesc {
    std::span<const float>                rgba;
    std::span<const float>                lightingRgba;
    std::span<const std::array<float, 3>> diffuseSH;
    Extent2D                              extent {};
    uint64_t                              contentHash  = 0;
    bool                                  renderSkybox = false;
};

struct Config {
    String64 appName {"Zahlen Engine"};
    bool     vsync = true;
    ValidationMode   validationMode   = ValidationMode::On;
    DeviceLostPolicy deviceLostPolicy = DeviceLostPolicy::Recover;
    bool enableMeshShading = true;
    // false skips the global-key query and every store lookup.
    bool enablePipelineBinaries = true;
    // Non-owning: the bytes must outlive Create().
    std::span<const uint8_t> initialPipelineBinaryData;
    // Null: fault reported on stderr, binary dropped.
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

    // Flushed by the next RenderScene/DispatchSimulations; queues are cleared at
    // frame end, so hosts never pair these with a matching Clear.
    void AddLines(std::span<const LineSegment> lines) noexcept;
    void AddRibbons(std::span<const TransientRibbon> ribbons) noexcept;
    void AddBillboards(TextureID texture, std::span<const BillboardQuad> quads, bool additive) noexcept;
    void AddTriangles(std::span<const VertexPosition> positions, std::span<const VertexSurface> surfaces) noexcept;
    void SubmitParticleEmitters(std::span<const ParticleEmitterSubmission> submissions) noexcept;
    void SubmitMeshParticleEmitters(std::span<const MeshParticleEmitterSubmission> submissions) noexcept;
    void ClearImmediateDraws() noexcept;

    Context(PrivateToken token, std::unique_ptr<Session> session) noexcept;
    ~Context();

    // False once released; every other method here requires a live renderer.
    [[nodiscard]] explicit operator bool() const noexcept {
        return _session != nullptr && !_released;
    }

    // Idempotent; inert afterwards (reports false).
    void Destroy() noexcept;

    // drainDevice=false (default) skips blocking waits -- for recovery and
    // dead-device teardown.
    void ReleaseDevice(bool drainDevice = false) noexcept;

    [[nodiscard]] auto IsLost() const noexcept -> bool {
        return _deviceLost.load(std::memory_order_acquire);
    }
    void MarkDeviceLost() noexcept;

    // Must be called before release: once the dying device is gone the fault
    // report cannot be taken.
    void DumpDeviceFaultReport() noexcept;

    // Empty when unavailable on this device. Call before Destroy(): after
    // teardown there is nothing left to extract.
    [[nodiscard]] std::vector<uint8_t> GetPipelineBinaryData() const noexcept;

    Context(const Context&)                    = delete;
    auto operator=(const Context&) -> Context& = delete;

    // requestedExtent is only consulted when the target cannot report its own;
    // zero means "pick a default".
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
    void RegisterGPUMaterial(MaterialID id, Material mat) noexcept;
    void RetainGPUMaterial(MaterialID id) noexcept;
    void UnregisterGPUMaterial(MaterialID id) noexcept;
    [[nodiscard]] auto CreateBuffer(Render::Buffer desc) -> BufferID;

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

    // Validates against this renderer's own joint buffers; no caller-side bound check needed.
    [[nodiscard]] auto UpdateJointMatrices(uint32_t offset, std::span<const ZHLN::Mat4x4> matrices) -> RenderResult;
    [[nodiscard]] auto AllocateJoints(uint32_t count) noexcept -> uint32_t;
    [[nodiscard]] auto RetainJoints(uint32_t offset) noexcept -> bool;
    void               FreeJoints(uint32_t offset, uint32_t count) noexcept;
    // Device-lost transfer: IDs and settings survive Context recreation via
    // extract/adopt.
    [[nodiscard]] auto ExtractVirtualResources() noexcept -> VirtualResourceState;
    [[nodiscard]] auto AdoptVirtualResources(VirtualResourceState state) noexcept -> std::expected<void, ErrorCode>;
    void               ClearRetiringJointRanges() noexcept;
    uint32_t AllocateMorphDeltas(std::span<const float> deltas);
    // Safe once per allocation; out-of-range or zero counts are ignored.
    void FreeMorphDeltas(uint32_t offset, uint32_t count) noexcept;


    [[nodiscard]] PipelineStatsCapture CapturePipelineStats() noexcept;

    RenderResult BuildBufferBLAS(BufferID positions, uint32_t vertexCount, BufferID indices, uint32_t indexCount) noexcept;
    RenderResult BuildMeshBLAS(Mesh& mesh) noexcept;

    [[nodiscard]] std::expected<void, ErrorCode> SetShadowResolution(uint32_t resolution);
    [[nodiscard]] auto                           ProvokeDeviceLost() -> std::expected<void, ErrorCode>;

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
    [[nodiscard]] static auto MakeFrameTarget(const TargetKey& key) noexcept -> FrameTarget;
    [[nodiscard]] static auto UnpackFrameTarget(const FrameTarget& target) noexcept -> TargetKey;
    auto RenderSubmittedUI(WindowID window, const FrameTarget& target) noexcept -> FrameOutcome<FrameSkipped>;
    [[nodiscard]] auto DispatchSimulations(float dt) noexcept -> RenderResult;
    [[nodiscard]] auto PrepareScene(
        const Camera& cam, const FrameData& frame, const ZHLN::Mat4x4& shadowProjView, std::span<const Render::Light> lights, float dt
    ) noexcept -> std::expected<uint64_t, ErrorCode>;
    [[nodiscard]] auto                            RenderScene(const SceneView& view, const GraphicsSettings& settings) noexcept -> FrameOutcome<FrameSkipped>;
    [[nodiscard]] auto                            RenderUI(const UIView& view, UIDrawData uiData) noexcept -> FrameOutcome<FrameSkipped>;
    [[nodiscard]] FrameOutcome<PresentSuboptimal> EndFrame() noexcept;
    void                                          AbortFrame() noexcept;
    [[nodiscard]] auto IsInert() const noexcept -> bool {
        return _session == nullptr || _released || _deviceLost.load(std::memory_order_acquire);
    }
    // Under Terminate, latches device loss and flushes the fault report once.
    void NoteError(ErrorCode code) noexcept;

    std::unique_ptr<Session> _session;
    // Set before the session resets, so "released" reads correctly mid-teardown.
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
        return _diagnostics != nullptr;
    }

    [[nodiscard]] GpuPipelineCounters Consume() noexcept;

  private:
    friend class Context;
    explicit PipelineStatsCapture(Diagnostics* diagnostics) noexcept: _diagnostics(diagnostics) {
    }

    Diagnostics* _diagnostics = nullptr;
};

} // namespace ZHLN::Renderer
