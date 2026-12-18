// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Presentation/Target.hpp"
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Math/Camera.hpp>
#include <Zahlen/Render/IDs.hpp>
#include <Core/ErrorCode.hpp>
#include <Zahlen/Core/Hash.hpp>
#include <Zahlen/Core/Optional.hpp>
#include <Zahlen/Math/Geometry2D.hpp>
#include <Zahlen/Render/GraphicsSettings.hpp>
#include <Zahlen/Render/ParticleEmitter.hpp>
#include <Zahlen/Render/CapturedFrame.hpp>
#include <Zahlen/Render/FrameData.hpp>
#include <Zahlen/Render/FrameResult.hpp>
#include <Render/FrameScope.hpp>
#include <Zahlen/Render/IDs.hpp>
#include <Threading/Mutex.hpp>
#include <algorithm>
#include <utility>
#include <vector>
#include <Zahlen/Render/Info.hpp>
#include <Zahlen/Render/PipelineStats.hpp>
#include <Zahlen/Render/PresentTiming.hpp>
#include <Render/Context.hpp>
#include <Render/GraphDump.hpp>
#include <Render/SceneData.hpp>
#include <Zahlen/Render/Types.hpp>
#include <Zahlen/Render/View.hpp>
#include <Zahlen/Render/Vertex.hpp>
#include <Zahlen/GUI/Data.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include <Render/Outcome.hpp>

namespace ZHLN::Renderer {

namespace {

inline constexpr std::string_view kNullRendererName = "Null";
inline constexpr std::string_view kNullGpuName      = "World-Only Null Device";
inline constexpr std::string_view kNullGraphDump    = "digraph RenderGraph {\n  label=\"ZHLN_BUILD_RENDER=OFF (null renderer)\";\n}\n";

std::atomic<uint64_t> gNextNullRendererToken {1};
std::atomic<uint64_t> gNextNullBufferId {1};
std::atomic<uint64_t> gNextNullTextureId {4}; // Reserve SystemTextures {0..3}.

} // namespace

struct Context::Impl {
    struct UISubmission {
        WindowID window;
        std::vector<UIBatch> batches;
        std::vector<VertexPosition> positions;
        std::vector<VertexSurface> surfaces;
    };
    std::vector<UISubmission> submittedUI;
    PresentationTarget&                       primaryTarget;
    uint64_t                                  rendererToken   = gNextNullRendererToken.fetch_add(1, std::memory_order_relaxed);
    Extent2D                                  resolution      {.width = 1280, .height = 720};
    ViewportRect                              viewport        {};
    GraphicsSettings                          settings        {};
    uint32_t                                  frameIndex      = 0;
    uint64_t                                  frameToken      = 1;
    uint64_t                                  nextAcquisition = 1;
    uint64_t                                  nextPipelineId  = 1;
    JointRangeAllocator                       jointAllocator {kDefaultJointPaletteCapacity};
    VirtualResourceState                      virtualResources;
    bool                                      frameOpen               = false;
    bool                                      hasEnvironmentRadiance  = false;
    std::unordered_set<BufferID>              liveBuffers;
    std::unordered_set<TextureID>             liveTextures {SystemTextures::Black, SystemTextures::White, SystemTextures::FlatNormal};
    std::unordered_map<MaterialID, Material>  gpuMaterials;
    std::unordered_map<uintptr_t, FrameTarget> acquiredTargets;

    Impl(PresentationTarget& target, const Extent2D requestedExtent) noexcept: primaryTarget(target) {
        // The target's own extent wins; the host's request is the fallback for a
        // headless/offscreen target that reports nothing of its own.
        const Extent2D targetExtent = target.GetFramebufferExtent();
        if (targetExtent.width != 0 && targetExtent.height != 0) {
            resolution = targetExtent;
        } else if (requestedExtent.width != 0 && requestedExtent.height != 0) {
            resolution = requestedExtent;
        }
    }

    [[nodiscard]] auto AllocateTexture() -> TextureID {
        const TextureID id {gNextNullTextureId.fetch_add(1, std::memory_order_relaxed)};
        liveTextures.insert(id);
        return id;
    }
};

Context::Context(PrivateToken, std::unique_ptr<Impl> impl) noexcept: _impl(std::move(impl)) {
}

void Context::MarkDeviceLost() noexcept {
    _deviceLost.store(true, std::memory_order_release);
}

void Context::NoteError(const ErrorCode code) noexcept {
    if (_deviceLostPolicy == DeviceLostPolicy::Terminate && code == FrameResult::DeviceLost) {
        MarkDeviceLost();
    }
}

Context::~Context() {
    Destroy();
}

void Context::ReleaseDevice(bool /*drainDevice*/) noexcept {
    // There is no device to release, and the state this backend owns is a handful of
    // containers plus a target reference -- so releasing it means emptying it in
    // place, not handing the implementation back. Dropping the implementation here
    // (as the Vulkan backend does) would turn every method a host is allowed to
    // poll after teardown -- GetFramebufferSize, GetSettings, EndFrame, the buffer
    // and texture handles -- into a null dereference, for no resources saved.
    // _released is the state; operator bool() reports it.
    if (_impl == nullptr || _released) {
        return;
    }
    _released = true;
    _impl->gpuMaterials.clear();
    _impl->liveTextures.clear();
    _impl->liveBuffers.clear();
    _impl->acquiredTargets.clear();
    _impl->virtualResources.Clear();
    _impl->hasEnvironmentRadiance = false;
    _impl->frameOpen = false;
}

void Context::Destroy() noexcept {
    // No device to drain and no fault report to dump: the release is the whole job.
    ReleaseDevice();
}

void Context::DumpDeviceFaultReport() noexcept {
    // The null renderer has no device, so there is never a fault report to write.
}

auto Context::GetPipelineBinaryData() const noexcept -> std::vector<uint8_t> {
    return {};
}

auto Context::Create(PresentationTarget& target, const Config& cfg, const Extent2D requestedExtent) noexcept
    -> std::expected<std::unique_ptr<Context>, ErrorCode> {
    auto impl                            = std::make_unique<Impl>(target, requestedExtent);
    impl->virtualResources.retainBackups = (cfg.deviceLostPolicy == DeviceLostPolicy::Recover);
    auto ctx                             = std::make_unique<Context>(PrivateToken {}, std::move(impl));
    ctx->_deviceLostPolicy               = cfg.deviceLostPolicy;
    return ctx;
}

auto Context::GetFramebufferSize() const -> std::optional<Extent2D> {
    const Extent2D ext = _impl->primaryTarget.GetFramebufferExtent();
    if (ext.width != 0 && ext.height != 0) {
        return ext;
    }
    if (_impl->primaryTarget.IsHeadless() && _impl->resolution.width != 0 && _impl->resolution.height != 0) {
        return _impl->resolution;
    }
    return std::nullopt;
}

auto Context::BeginFrame() noexcept -> FrameOutcome<FrameScope> {
    if (IsLost()) {
        return std::unexpected(FrameResult::DeviceLost);
    }
    if (!_impl || _released) {
        return std::optional<FrameScope> {};
    }
    // No GPU ring to fence: retiring ranges are reusable immediately.
    for (uint32_t slot = 0; slot < 3; ++slot) _impl->jointAllocator.ClearRetiringForSlot(slot, 3, [](uint32_t, uint32_t) noexcept {});
    const auto fbSize = GetFramebufferSize();
    if (!fbSize.has_value() || fbSize->width == 0 || fbSize->height == 0) {
        return std::optional<FrameScope> {};
    }
    _impl->resolution = *fbSize;
    _impl->frameOpen  = true;
    return std::optional<FrameScope> {FrameScope {*this}};
}

void Context::SetResolution(Extent2D resolution) {
    if (resolution.width != 0 && resolution.height != 0) {
        _impl->resolution = resolution;
    }
}

void Context::SetViewport(const ViewportRect& rect) noexcept {
    _impl->viewport = rect;
}

auto Context::GetViewport() const noexcept -> ViewportRect {
    if (_impl->viewport.width != 0 && _impl->viewport.height != 0) {
        return _impl->viewport;
    }
    return ViewportRect {
        .x      = 0,
        .y      = 0,
        .width  = _impl->resolution.width,
        .height = _impl->resolution.height,
    };
}

auto Context::GetViewportAspect() const noexcept -> float {
    const ViewportRect vp = GetViewport();
    if (vp.height == 0) {
        return 1.0f;
    }
    return static_cast<float>(vp.width) / static_cast<float>(vp.height);
}

auto Context::GetInfo() const noexcept -> RenderInfo {
    return RenderInfo {
        .rendererName         = kNullRendererName,
        .gpuName              = kNullGpuName,
        .deviceType           = PhysicalDeviceType::CPU,
        .presentationMode     = PresentationMode::OffscreenOnly,
        .pacingPolicy         = PacingPolicy::LegacyVBlank,
        .meshShadingSupported = false,
        .meshShadingActive    = false,
        .rayTracingSupported  = false,
    };
}

auto Context::GetFrameIndex() const noexcept -> uint32_t {
    return _impl->frameIndex;
}

auto Context::GetPacedDeltaTime() const noexcept -> std::optional<float> {
    return std::nullopt;
}

auto Context::GetPresentTiming() const noexcept -> PresentTimingMetrics {
    return {};
}

auto Context::GetGPUMaterial(MaterialID id) const noexcept -> std::optional<Material> {
    if (const auto it = _impl->gpuMaterials.find(id); it != _impl->gpuMaterials.end()) {
        return it->second;
    }
    return std::nullopt;
}

void Context::RegisterGPUMaterial(MaterialID id, Material mat) noexcept {
    if (id != MaterialID {}) {
        _impl->gpuMaterials.insert_or_assign(id, mat);
        _impl->virtualResources.RecordMaterial(id, MaterialToBuildDesc(mat));
    }
}

void Context::UnregisterGPUMaterial(MaterialID id) noexcept {
    _impl->virtualResources.EraseMaterial(id);
    _impl->gpuMaterials.erase(id);
}

auto Context::CreateBuffer(Render::Buffer desc) -> BufferID {
    const size_t byteSize = !desc.data.empty() ? desc.data.size_bytes() : desc.size;
    if (byteSize == 0) {
        return {};
    }
    const BufferID id {gNextNullBufferId.fetch_add(1, std::memory_order_relaxed)};
    _impl->liveBuffers.insert(id);
    _impl->virtualResources.RecordBuffer(id, desc.usage, byteSize, desc.stride, desc.data);
    return id;
}

auto Context::CreateMeshletBuffer(std::span<const Render::Meshlet> meshlets) -> BufferID {
    if (meshlets.empty()) {
        return {};
    }
    const BufferID id {gNextNullBufferId.fetch_add(1, std::memory_order_relaxed)};
    _impl->liveBuffers.insert(id);
    _impl->virtualResources.RecordBuffer(
        id, BufferUsage::Storage, meshlets.size() * sizeof(Render::Meshlet),
        static_cast<uint32_t>(sizeof(Render::Meshlet)), {}
    );
    return id;
}

auto Context::UploadMeshlets(const MeshletBuildResult& built) -> MeshletStreams {
    if (built.Empty() || built.vertices.empty() || built.triangles.empty()) {
        return {};
    }

    const BufferID meshlets  = CreateMeshletBuffer(built.meshlets);
    const BufferID vertices  = CreateBuffer<BufferUsage::Storage>(built.vertices);
    const BufferID triangles = CreateBuffer<BufferUsage::Storage>(built.triangles);
    if (!meshlets || !vertices || !triangles) {
        DestroyBuffer(meshlets);
        DestroyBuffer(vertices);
        DestroyBuffer(triangles);
        return {};
    }

    return MeshletStreams {
        .meshlets  = meshlets,
        .vertices  = vertices,
        .triangles = triangles,
        .count     = static_cast<uint32_t>(built.meshlets.size()),
    };
}

void Context::DestroyBuffer(BufferID handle) {
    if (handle) {
        _impl->virtualResources.EraseBuffer(handle);
        _impl->liveBuffers.erase(handle);
    }
}

auto Context::UpdateBuffer(BufferID handle, std::span<const std::byte> bytes) noexcept -> std::expected<void, ErrorCode> {
    if (!handle || !_impl->liveBuffers.contains(handle)) {
        return std::unexpected(RenderFeatureError::UnresolvedMeshID);
    }
    _impl->virtualResources.UpdateBuffer(handle, bytes);
    return {};
}

auto Context::CreateMaterial(const MaterialBuildDesc& desc) -> std::expected<Material, ErrorCode> {
    const auto pipeline = PipelineID {_impl->nextPipelineId++};
    const auto prePass  = (desc.alphaBlend || desc.alphaMode == 2 || desc.transmissionFactor > 0.0f)
        ? PipelineID {_impl->nextPipelineId++}
        : PipelineID {};

    return Material {
        .pipeline                       = pipeline,
        .prePassPipeline                = prePass,
        .albedoMap                      = desc.albedoMap,
        .normalMap                      = desc.normalMap,
        .pbrMap                         = desc.pbrMap,
        .emissiveMap                    = desc.emissiveMap,
        .bakedIrradianceMap             = desc.bakedIrradianceMap,
        .bakedIrradianceScale           = std::max(desc.bakedIrradianceScale, 0.0f),
        .baseColorFactor                = desc.baseColor,
        .emissiveFactor                 = desc.emissive,
        .metallicFactor                 = desc.metallic,
        .roughnessFactor                = desc.roughness,
        .alphaCutoff                    = desc.alphaCutoff,
        .alphaMode                      = desc.alphaMode,
        .doubleSided                    = desc.doubleSided,
        .unlit                          = desc.unlit,
        .additiveBlend                  = desc.additiveBlend,
        .transmissionFactor             = desc.transmissionFactor,
        .transmissionMap                = desc.transmissionMap,
        .iridescenceFactor              = desc.iridescenceFactor,
        .filmThicknessNm                = desc.filmThicknessNm,
        .filmThicknessMinNm             = desc.filmThicknessMinNm,
        .volumeThicknessM               = desc.volumeThicknessM,
        .ior                            = desc.ior,
        .normalScale                    = desc.normalScale,
        .filmThicknessMap               = desc.filmThicknessMap,
        .iridescenceMap                 = desc.iridescenceMap,
        .volumeThicknessMap             = desc.volumeThicknessMap,
        .clearcoatFactor                = desc.clearcoatFactor,
        .clearcoatRoughnessFactor       = desc.clearcoatRoughnessFactor,
        .clearcoatNormalScale           = desc.clearcoatNormalScale,
        .clearcoatMap                   = desc.clearcoatMap,
        .clearcoatRoughnessMap          = desc.clearcoatRoughnessMap,
        .clearcoatNormalMap             = desc.clearcoatNormalMap,
        .anisotropyStrength             = desc.anisotropyStrength,
        .anisotropyRotation             = desc.anisotropyRotation,
        .anisotropyMap                  = desc.anisotropyMap,
        .sheenColorFactor               = desc.sheenColorFactor,
        .sheenRoughnessFactor           = desc.sheenRoughnessFactor,
        .sheenColorMap                  = desc.sheenColorMap,
        .sheenRoughnessMap              = desc.sheenRoughnessMap,
        .occlusionMap                   = desc.occlusionMap,
        .occlusionStrength              = desc.occlusionStrength,
        .specularEnabled                = desc.specularEnabled,
        .environmentReflectionEnabled   = desc.environmentReflectionEnabled,
        .environmentReflectionAlphaMask = desc.environmentReflectionAlphaMask,
        .environmentReflectionFactor    = desc.environmentReflectionFactor,
        .specularFactor                 = desc.specularFactor,
        .specularColorFactor            = desc.specularColorFactor,
        .specularMap                    = desc.specularMap,
        .specularTexMode                = desc.specularTexMode,
        .textureSamplers                = desc.textureSamplers,
        .textureTransforms              = desc.textureTransforms,
    };
}

auto Context::AcquireTarget(const PresentationTarget& target) noexcept -> FrameOutcome<FrameTarget> {
    if (IsLost()) {
        return std::unexpected(FrameResult::DeviceLost);
    }
    if (!_impl || _released || target.WasClosed()) {
        return std::optional<FrameTarget> {};
    }
    const Extent2D ext = target.GetFramebufferExtent();
    if (!target.IsHeadless() && (ext.width == 0 || ext.height == 0)) {
        return std::optional<FrameTarget> {};
    }
    const auto key = reinterpret_cast<uintptr_t>(&target);
    if (const auto it = _impl->acquiredTargets.find(key); it != _impl->acquiredTargets.end()) {
        return std::optional<FrameTarget> {it->second};
    }
    const FrameTarget acquired {_impl->rendererToken, _impl->frameToken, static_cast<uint64_t>(key), _impl->nextAcquisition++};
    _impl->acquiredTargets.emplace(key, acquired);
    return std::optional<FrameTarget> {acquired};
}

auto Context::GetAcquiredTarget(const PresentationTarget& target) noexcept -> std::optional<FrameTarget> {
    const auto key = reinterpret_cast<uintptr_t>(&target);
    if (const auto it = _impl->acquiredTargets.find(key); it != _impl->acquiredTargets.end()) {
        return it->second;
    }
    return std::nullopt;
}

auto Context::ReleaseTarget(const PresentationTarget& target) noexcept -> std::expected<void, ErrorCode> {
    if (!_impl) {
        return {};
    }
    _impl->acquiredTargets.erase(reinterpret_cast<uintptr_t>(&target));
    return {};
}

auto Context::CreateRenderTexture(Extent2D extent, TextureFormat format) -> std::expected<TextureID, ErrorCode> {
    if (extent.width == 0 || extent.height == 0) {
        return TextureID {};
    }
    if (format != TextureFormat::RGBA8_UNorm && format != TextureFormat::RGBA16F) {
        return std::unexpected(TextureDataError::UnsupportedFormat);
    }
    const TextureID id = _impl->AllocateTexture();
    _impl->virtualResources.RecordRenderTexture(id, extent, format);
    return id;
}

void Context::DestroyRenderTexture(TextureID handle) noexcept {
    if (handle > SystemTextures::FlatNormal) {
        _impl->virtualResources.EraseTexture(handle);
        _impl->liveTextures.erase(handle);
    }
}

auto Context::CreateTexture(
    Extent2D                   extent,
    std::span<const std::byte> pixels,
    TextureFormat              format,
    MipMode                    mips
) -> std::expected<TextureID, ErrorCode> {
    if (mips != MipMode::Generate && mips != MipMode::Single) {
        return std::unexpected(TextureDataError::InvalidPixels);
    }
    const size_t   bpp    = BytesPerPixel(format);
    const uint64_t texels = static_cast<uint64_t>(extent.width) * extent.height;
    if (bpp == 0u || texels == 0u || texels > SIZE_MAX / bpp || pixels.size() != static_cast<size_t>(texels) * bpp) {
        return std::unexpected(TextureDataError::InvalidPixels);
    }
    const TextureID id = _impl->AllocateTexture();
    _impl->virtualResources.RecordTexture2D(id, extent, format, mips, pixels);
    return id;
}

auto Context::CreateTextureCube(std::array<std::span<const std::byte>, 6> faces, uint32_t faceSize) -> std::expected<TextureID, ErrorCode> {
    if (faceSize == 0 || faces[0].empty()) {
        return TextureID {};
    }
    const TextureID id = _impl->AllocateTexture();
    _impl->virtualResources.RecordTextureCube(id, faceSize, faces);
    return id;
}

void Context::UnloadTexture(TextureID handle) {
    if (handle > SystemTextures::FlatNormal) {
        _impl->virtualResources.EraseTexture(handle);
        _impl->liveTextures.erase(handle);
    }
}

auto Context::UpdateJointMatrices(uint32_t offset, std::span<const ZHLN::Mat4x4> matrices) -> RenderResult {
    const auto capacity = _impl->jointAllocator.Capacity();
    if (offset > capacity || matrices.size() > capacity - offset) {
        return std::unexpected(ErrorCode {RenderFeatureError::JointPaletteOutOfRange});
    }
    _impl->virtualResources.RecordJointUpdate(offset, matrices);
    return {};
}
auto Context::AllocateJoints(uint32_t count) noexcept -> uint32_t { return _impl->jointAllocator.Allocate(count); }
auto Context::RetainJoints(uint32_t offset) noexcept -> bool { return _impl->jointAllocator.Retain(offset); }
void Context::FreeJoints(uint32_t offset, uint32_t count) noexcept {
    if (_impl->jointAllocator.Release(offset, count)) {
        _impl->virtualResources.ClearJointRange(offset, count);
    }
}
void Context::ClearRetiringJointRanges() noexcept {}

auto Context::ExtractVirtualResources() noexcept -> VirtualResourceState {
    VirtualResourceState state = std::move(_impl->virtualResources);
    state.jointAllocator       = std::move(_impl->jointAllocator);
    state.settings             = _impl->settings;
    state.hasSettings          = true;
    if (_impl->viewport.width != 0U || _impl->viewport.height != 0U) {
        state.customViewport = _impl->viewport;
    }
    return state;
}

auto Context::AdoptVirtualResources(VirtualResourceState state) noexcept -> std::expected<void, ErrorCode> {
    state.retainBackups = (_deviceLostPolicy == DeviceLostPolicy::Recover);
    if (state.customViewport.has_value()) {
        _impl->viewport = *state.customViewport;
    }
    if (state.hasSettings) {
        _impl->settings = state.settings;
    }
    _impl->jointAllocator = std::move(state.jointAllocator);

    _impl->liveBuffers.clear();
    _impl->liveBuffers.reserve(state.buffers.size());
    for (const auto& [id, rec]: state.buffers) {
        (void)rec;
        _impl->liveBuffers.insert(id);
    }

    _impl->liveTextures = {SystemTextures::Black, SystemTextures::White, SystemTextures::FlatNormal};
    for (const auto& [id, rec]: state.textures2D) {
        (void)rec;
        _impl->liveTextures.insert(id);
    }
    for (const auto& [id, rec]: state.textureCubes) {
        (void)rec;
        _impl->liveTextures.insert(id);
    }
    for (const auto& [id, rec]: state.renderTextures) {
        (void)rec;
        _impl->liveTextures.insert(id);
    }

    _impl->gpuMaterials.clear();
    for (const auto& [id, desc]: state.materials) {
        if (auto created = CreateMaterial(desc)) {
            _impl->gpuMaterials.insert_or_assign(id, *created);
        }
    }

    _impl->hasEnvironmentRadiance = state.environment.has_value();
    _impl->virtualResources       = std::move(state);
    return {};
}

auto Context::AllocateMorphDeltas(std::span<const float> deltas) -> uint32_t {
    ZHLN::MutexGuard guard(_impl->virtualResources.mutex);
    return _impl->virtualResources.morphDeltas.Allocate(
        deltas, std::numeric_limits<uint32_t>::max(), _impl->virtualResources.retainBackups
    );
}

void Context::FreeMorphDeltas(uint32_t offset, uint32_t count) noexcept {
    if (count == 0U) {
        return;
    }
    ZHLN::MutexGuard guard(_impl->virtualResources.mutex);
    _impl->virtualResources.morphDeltas.Free(offset, count, std::numeric_limits<uint32_t>::max());
}


auto Context::CapturePipelineStats() noexcept -> PipelineStatsCapture {
    return PipelineStatsCapture {_impl.get()};
}

auto Context::BuildBufferBLAS(BufferID positions, uint32_t vertexCount, BufferID indices, uint32_t indexCount) noexcept
    -> RenderResult {
    (void) indices;
    (void) indexCount;
    if (!positions || vertexCount == 0 || !_impl->liveBuffers.contains(positions)) {
        return std::unexpected(RenderFeatureError::UnresolvedMeshID);
    }
    return std::unexpected(RenderFeatureError::FeatureNotSupported);
}

auto Context::BuildMeshBLAS(Mesh& mesh) noexcept -> RenderResult {
    if (!mesh.positions || !_impl->liveBuffers.contains(mesh.positions)) {
        return std::unexpected(RenderFeatureError::UnresolvedMeshID);
    }
    return std::unexpected(RenderFeatureError::FeatureNotSupported);
}

auto Context::SetShadowResolution(uint32_t resolution) -> std::expected<void, ErrorCode> {
    _impl->settings.shadows.resolution = resolution;
    return {};
}

auto Context::ProvokeDeviceLost() -> std::expected<void, ErrorCode> {
    // The null renderer has no device to lose, so it does not log: it hands back
    // the code the real renderer would produce, and the engine's recovery path
    // reports it exactly as it would in production.
    NoteError(FrameResult::DeviceLost);
    return std::unexpected(FrameResult::DeviceLost);
}

auto Context::CaptureFrame() noexcept -> std::expected<CapturedFrame, ErrorCode> {
    const Extent2D ext        = _impl->resolution;
    const size_t   pixelCount = static_cast<size_t>(ext.width) * static_cast<size_t>(ext.height);
    return CapturedFrame {
        .extent  = ext,
        .format  = PixelFormat::Rgba8,
        .pixels  = std::vector<uint8_t>(pixelCount * 4u, 0u),
        .metrics = FrameCaptureMetrics {
            .meanLuma          = 0.0,
            .litPixels         = 0,
            .transparentPixels = pixelCount,
        },
    };
}

auto Context::SetEnvironmentRadiance(const EnvironmentRadianceDesc& desc) noexcept -> std::expected<void, ErrorCode> {
    _impl->virtualResources.RecordEnvironment(
        desc.rgba, desc.lightingRgba, desc.diffuseSH, desc.extent, desc.contentHash, desc.renderSkybox
    );
    _impl->hasEnvironmentRadiance = !desc.rgba.empty();
    return {};
}

auto Context::HasEnvironmentRadiance() const noexcept -> bool {
    return _impl && _impl->hasEnvironmentRadiance;
}

void Context::ClearDrawQueues() noexcept {
}

void Context::ApplySettings(GraphicsSettings newSettings) noexcept {
    _impl->settings = newSettings;
}

auto Context::GetSettings() const noexcept -> const GraphicsSettings& {
    return _impl->settings;
}

void Context::SetGISettings(GISettings settings) noexcept {
    _impl->settings.post = settings;
}

void Context::SetAAState(AAState state) {
    _impl->settings.antiAliasing = state;
}

void Context::Draw(const Material& /*material*/, const Mesh& /*mesh*/, const DrawParams& /*params*/) noexcept {
}

void Context::DrawCSG(const Material& /*eyeMaterial*/, const Mesh& /*eyeMesh*/, const CSGDrawParams& /*params*/) noexcept {
}

void Context::DrawDecal(const DecalParams& /*params*/) noexcept {
}

void Context::SubmitParticleEmitter(
    uint64_t /*emitterId*/, uint32_t /*maxParticles*/, const Particles::Emitter& /*desc*/, TextureID /*texture*/, bool /*additive*/
) {
}

void Context::SubmitMeshParticleEmitter(
    uint64_t /*emitterId*/, uint32_t /*maxParticles*/, const Particles::MeshEmitter& /*desc*/, const MeshBuffers& /*mesh*/,
    MaterialID /*mat*/
) {
}

void Context::DrawBillboards(TextureID /*texture*/, std::span<const BillboardQuad> /*billboards*/, bool /*additive*/) {
}

auto Context::DispatchSimulations(float /*dt*/) noexcept -> RenderResult {
    return {};
}

void Context::SetFrameData(
    const Camera& /*cam*/, const FrameData& /*frame*/, const ZHLN::Mat4x4& /*shadowProjView*/, std::span<const Render::Light> /*lights*/, float /*dt*/
) noexcept {
}

void Context::ApplySimulationData(const SceneData& /*scene*/) noexcept {
}

void Context::ApplyDrawData(const SceneData& /*scene*/) noexcept {
}

auto Context::RenderScene(const SceneView& /*view*/, const GraphicsSettings& /*settings*/) noexcept -> FrameOutcome<FrameSkipped> {
    return std::optional<FrameSkipped> {};
}

void Context::SubmitUI(WindowID window, const UIDrawData& data, bool append) {
    if (!append) std::erase_if(_impl->submittedUI, [window](const auto& value) { return value.window == window; });
    if (data.Empty() || data.positions.size() != data.surfaces.size()) return;
    for (const auto& batch: data.batches) {
        if (batch.vertexStart > data.positions.size() || batch.vertexCount > data.positions.size() - batch.vertexStart) return;
    }
    _impl->submittedUI.push_back({window, {data.batches.begin(), data.batches.end()},
                                 {data.positions.begin(), data.positions.end()}, {data.surfaces.begin(), data.surfaces.end()}});
}
bool Context::HasSubmittedUI(WindowID window) const noexcept {
    return std::ranges::any_of(_impl->submittedUI, [window](const auto& value) { return value.window == window; });
}
void Context::ClearSubmittedUI() noexcept { _impl->submittedUI.clear(); }
auto Context::RenderSubmittedUI(WindowID window, const FrameTarget& target) noexcept -> FrameOutcome<FrameSkipped> {
    for (const auto& data: _impl->submittedUI) {
        if (data.window != window) continue;
        const auto drawn = RenderUI(UIView {.viewport = {}, .target = target, .frameIndex = GetFrameIndex()},
                                    UIDrawData {.batches = data.batches, .positions = data.positions, .surfaces = data.surfaces});
        if (!drawn) return std::unexpected(drawn.error());
    }
    return std::optional<FrameSkipped> {};
}
auto FrameScope::RenderSubmittedUI(WindowID window, const FrameTarget& target) noexcept -> FrameOutcome<FrameSkipped> {
    if (_rc == nullptr) return std::optional<FrameSkipped> {};
    return _rc->RenderSubmittedUI(window, target);
}

auto Context::RenderUI(const UIView& /*view*/, UIDrawData /*uiData*/) noexcept -> FrameOutcome<FrameSkipped> {
    return std::optional<FrameSkipped> {};
}

auto Context::EndFrame() noexcept -> FrameOutcome<PresentSuboptimal> {
    if (IsLost()) {
        return std::unexpected(FrameResult::DeviceLost);
    }
    if (_impl == nullptr || _released) {
        return std::optional<PresentSuboptimal> {};
    }
    _impl->frameOpen = false;
    _impl->acquiredTargets.clear();
    ++_impl->frameIndex;
    ++_impl->frameToken;
    return std::optional<PresentSuboptimal> {};
}

void Context::AbortFrame() noexcept {
    _impl->frameOpen = false;
    _impl->acquiredTargets.clear();
    ++_impl->frameToken;
}

void Context::DrawDebugTriangles(
    std::span<const VertexPosition> /*positions*/, std::span<const VertexSurface> /*surfaces*/, const Material& /*material*/
) noexcept {
}

FrameScope::FrameScope(Context& rc) noexcept: _rc(&rc) {
}

FrameScope::FrameScope(FrameScope&& other) noexcept: _rc(other._rc), _ended(other._ended) {
    other._rc    = nullptr;
    other._ended = true;
}

auto FrameScope::operator=(FrameScope&& other) noexcept -> FrameScope& {
    if (this == &other) {
        return *this;
    }
    if (_rc != nullptr && !_ended) {
        _rc->AbortFrame();
    }
    _rc          = other._rc;
    _ended       = other._ended;
    other._rc    = nullptr;
    other._ended = true;
    return *this;
}

FrameScope::~FrameScope() {
    Cancel();
}

void FrameScope::Cancel() noexcept {
    if (_rc != nullptr && !_ended) {
        _rc->AbortFrame();
        _ended = true;
    }
}

auto FrameScope::DispatchSimulations(const SceneData& scene, float dt) noexcept -> RenderResult {
    if (_rc == nullptr) {
        return {};
    }
    _rc->ApplySimulationData(scene);
    return _rc->DispatchSimulations(dt);
}

auto FrameScope::RenderScene(const SceneRenderPass& pass, const SceneData& scene) noexcept -> FrameOutcome<FrameSkipped> {
    if (_rc == nullptr) {
        return std::optional<FrameSkipped> {FrameSkipped {}};
    }
    _rc->SetFrameData(pass.camera, pass.frame, pass.shadowProjView, std::span<const Render::Light> {scene.lights.data(), scene.lights.size()}, scene.dt);
    _rc->ApplyDrawData(scene);
    return _rc->RenderScene(pass.view, pass.settings);
}

auto FrameScope::RenderUI(const UIView& view, UIDrawData uiData) noexcept -> FrameOutcome<FrameSkipped> {
    if (_rc == nullptr) {
        return std::optional<FrameSkipped> {FrameSkipped {}};
    }
    return _rc->RenderUI(view, uiData);
}

auto FrameScope::End() && noexcept -> FrameOutcome<PresentSuboptimal> {
    if (_rc == nullptr || _ended) {
        return std::optional<PresentSuboptimal> {};
    }
    _ended = true;
    return _rc->EndFrame();
}

PipelineStatsCapture::PipelineStatsCapture(PipelineStatsCapture&& other) noexcept: _impl(std::exchange(other._impl, nullptr)) {
}

auto PipelineStatsCapture::operator=(PipelineStatsCapture&& other) noexcept -> PipelineStatsCapture& {
    if (this != &other) {
        _impl = std::exchange(other._impl, nullptr);
    }
    return *this;
}

PipelineStatsCapture::~PipelineStatsCapture() noexcept = default;

auto PipelineStatsCapture::Consume() noexcept -> GpuPipelineCounters {
    _impl = nullptr;
    return {};
}

auto GetRenderGraphDump(AAMode /*currentMode*/) noexcept -> std::string_view {
    return kNullGraphDump;
}

} // namespace ZHLN::Renderer
