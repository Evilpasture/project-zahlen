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
#include <cstdio>
#include <cstdlib>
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

// The null backend defines Session as an empty shell so Context's member is a
// complete type here; nothing is ever constructed.
struct Session {};

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#endif

namespace {

[[noreturn]] void NullRendererUnavailable() noexcept {
    std::fputs("FATAL: Null renderer used with ZHLN_BUILD_RENDER=OFF.\n", stderr);
    std::abort();
}

} // namespace



Context::Context(PrivateToken, std::unique_ptr<Session>) noexcept {
    NullRendererUnavailable();
}

void Context::MarkDeviceLost() noexcept { NullRendererUnavailable(); }

void Context::NoteError(const ErrorCode code) noexcept { NullRendererUnavailable(); }

Context::~Context() { NullRendererUnavailable(); }

void Context::ReleaseDevice(bool /*drainDevice*/) noexcept { NullRendererUnavailable(); }

void Context::Destroy() noexcept { NullRendererUnavailable(); }

void Context::DumpDeviceFaultReport() noexcept { NullRendererUnavailable(); }

auto Context::GetPipelineBinaryData() const noexcept -> std::vector<uint8_t> { NullRendererUnavailable(); }

auto Context::Create(PresentationTarget& target, const Config& cfg, const Extent2D requestedExtent) noexcept
    -> std::expected<std::unique_ptr<Context>, ErrorCode> { NullRendererUnavailable(); }

auto Context::GetFramebufferSize() const -> std::optional<Extent2D> { NullRendererUnavailable(); }

auto Context::BeginFrame() noexcept -> FrameOutcome<FrameScope> { NullRendererUnavailable(); }

void Context::SetResolution(Extent2D resolution) { NullRendererUnavailable(); }

void Context::SetViewport(const ViewportRect& rect) noexcept { NullRendererUnavailable(); }

auto Context::GetViewport() const noexcept -> ViewportRect { NullRendererUnavailable(); }

auto Context::GetViewportAspect() const noexcept -> float { NullRendererUnavailable(); }

auto Context::GetInfo() const noexcept -> RenderInfo { NullRendererUnavailable(); }

auto Context::GetFrameIndex() const noexcept -> uint32_t { NullRendererUnavailable(); }

auto Context::GetFrameSerial() const noexcept -> uint64_t { NullRendererUnavailable(); }

auto Context::GetPacedDeltaTime() const noexcept -> std::optional<float> { NullRendererUnavailable(); }

auto Context::GetPresentTiming() const noexcept -> PresentTimingMetrics { NullRendererUnavailable(); }

auto Context::GetGPUMaterial(MaterialID id) const noexcept -> std::optional<Material> { NullRendererUnavailable(); }

void Context::RegisterGPUMaterial(MaterialID id, Material mat) noexcept { NullRendererUnavailable(); }

void Context::RetainGPUMaterial(MaterialID id) noexcept { NullRendererUnavailable(); }

void Context::UnregisterGPUMaterial(MaterialID id) noexcept { NullRendererUnavailable(); }

auto Context::CreateBuffer(Render::Buffer desc) -> BufferID { NullRendererUnavailable(); }

auto Context::CreateMeshletBuffer(std::span<const Render::Meshlet> meshlets) -> BufferID { NullRendererUnavailable(); }

auto Context::UploadMeshlets(const MeshletBuildResult& built) -> MeshletStreams { NullRendererUnavailable(); }

void Context::RetainBuffer(BufferID handle) noexcept { NullRendererUnavailable(); }

void Context::DestroyBuffer(BufferID handle) { NullRendererUnavailable(); }

auto Context::UpdateBuffer(BufferID handle, std::span<const std::byte> bytes) noexcept -> std::expected<void, ErrorCode> { NullRendererUnavailable(); }

auto Context::CreateMaterial(const MaterialBuildDesc& desc) -> std::expected<Material, ErrorCode> { NullRendererUnavailable(); }

auto Context::AcquireTarget(const PresentationTarget& target) noexcept -> FrameOutcome<FrameTarget> { NullRendererUnavailable(); }

auto Context::GetAcquiredTarget(const PresentationTarget& target) noexcept -> std::optional<FrameTarget> { NullRendererUnavailable(); }

auto Context::ReleaseTarget(const PresentationTarget& target) noexcept -> std::expected<void, ErrorCode> { NullRendererUnavailable(); }

auto Context::CreateRenderTexture(Extent2D extent, TextureFormat format) -> std::expected<TextureID, ErrorCode> { NullRendererUnavailable(); }

void Context::DestroyRenderTexture(TextureID handle) noexcept { NullRendererUnavailable(); }

auto Context::CreateTexture(
    Extent2D                   extent,
    std::span<const std::byte> pixels,
    TextureFormat              format,
    MipMode                    mips
) -> std::expected<TextureID, ErrorCode> { NullRendererUnavailable(); }

auto Context::CreateTextureCube(std::array<std::span<const std::byte>, 6> faces, uint32_t faceSize) -> std::expected<TextureID, ErrorCode> { NullRendererUnavailable(); }

void Context::RetainTexture(TextureID handle) noexcept { NullRendererUnavailable(); }

void Context::UnloadTexture(TextureID handle) { NullRendererUnavailable(); }

auto Context::UpdateJointMatrices(uint32_t offset, std::span<const ZHLN::Mat4x4> matrices) -> RenderResult { NullRendererUnavailable(); }
auto Context::AllocateJoints(uint32_t count) noexcept -> uint32_t { NullRendererUnavailable(); }
auto Context::RetainJoints(uint32_t offset) noexcept -> bool { NullRendererUnavailable(); }
void Context::FreeJoints(uint32_t offset, uint32_t count) noexcept { NullRendererUnavailable(); }
void Context::ClearRetiringJointRanges() noexcept { NullRendererUnavailable(); }

auto Context::ExtractVirtualResources() noexcept -> VirtualResourceState { NullRendererUnavailable(); }

auto Context::AdoptVirtualResources(VirtualResourceState state) noexcept -> std::expected<void, ErrorCode> { NullRendererUnavailable(); }

auto Context::AllocateMorphDeltas(std::span<const float> deltas) -> uint32_t { NullRendererUnavailable(); }

void Context::FreeMorphDeltas(uint32_t offset, uint32_t count) noexcept { NullRendererUnavailable(); }


auto Context::CapturePipelineStats() noexcept -> PipelineStatsCapture { NullRendererUnavailable(); }

auto Context::BuildBufferBLAS(BufferID positions, uint32_t vertexCount, BufferID indices, uint32_t indexCount) noexcept
    -> RenderResult { NullRendererUnavailable(); }

auto Context::BuildMeshBLAS(Mesh& mesh) noexcept -> RenderResult { NullRendererUnavailable(); }

auto Context::SetShadowResolution(uint32_t resolution) -> std::expected<void, ErrorCode> { NullRendererUnavailable(); }

auto Context::ProvokeDeviceLost() -> std::expected<void, ErrorCode> { NullRendererUnavailable(); }

auto Context::CaptureFrame() noexcept -> std::expected<CapturedFrame, ErrorCode> { NullRendererUnavailable(); }

auto Context::SetEnvironmentRadiance(const EnvironmentRadianceDesc& desc) noexcept -> std::expected<void, ErrorCode> { NullRendererUnavailable(); }

auto Context::HasEnvironmentRadiance() const noexcept -> bool { NullRendererUnavailable(); }

void Context::ClearDrawQueues() noexcept { NullRendererUnavailable(); }

void Context::ApplySettings(GraphicsSettings newSettings) noexcept { NullRendererUnavailable(); }

auto Context::GetSettings() const noexcept -> const GraphicsSettings& { NullRendererUnavailable(); }

void Context::SetGISettings(GISettings settings) noexcept { NullRendererUnavailable(); }

void Context::SetAAState(AAState state) { NullRendererUnavailable(); }

void Context::Draw(const Material& /*material*/, const Mesh& /*mesh*/, const DrawParams& /*params*/) noexcept { NullRendererUnavailable(); }

void Context::DrawCSG(const Material& /*eyeMaterial*/, const Mesh& /*eyeMesh*/, const CSGDrawParams& /*params*/) noexcept { NullRendererUnavailable(); }

void Context::DrawDecal(const DecalParams& /*params*/) noexcept { NullRendererUnavailable(); }

void Context::SubmitParticleEmitter(
    uint64_t /*emitterId*/, uint32_t /*maxParticles*/, const Particles::Emitter& /*desc*/, TextureID /*texture*/, bool /*additive*/
) { NullRendererUnavailable(); }

void Context::SubmitMeshParticleEmitter(
    uint64_t /*emitterId*/, uint32_t /*maxParticles*/, const Particles::MeshEmitter& /*desc*/, const MeshBuffers& /*mesh*/,
    MaterialID /*mat*/
) { NullRendererUnavailable(); }

void Context::DrawBillboards(TextureID /*texture*/, std::span<const BillboardQuad> /*billboards*/, bool /*additive*/) { NullRendererUnavailable(); }

auto Context::DispatchSimulations(float /*dt*/) noexcept -> RenderResult { NullRendererUnavailable(); }

auto Context::PrepareScene(
    const Camera& /*cam*/, const FrameData& /*frame*/, const ZHLN::Mat4x4& /*shadowProjView*/, std::span<const Render::Light> /*lights*/, float /*dt*/
) noexcept -> std::expected<uint64_t, ErrorCode> { NullRendererUnavailable(); }

void Context::AddLines(std::span<const LineSegment> /*lines*/) noexcept { NullRendererUnavailable(); }

void Context::AddRibbons(std::span<const TransientRibbon> /*ribbons*/) noexcept { NullRendererUnavailable(); }

void Context::AddBillboards(TextureID /*texture*/, std::span<const BillboardQuad> /*quads*/, bool /*additive*/) noexcept { NullRendererUnavailable(); }

void Context::AddTriangles(std::span<const VertexPosition> /*positions*/, std::span<const VertexSurface> /*surfaces*/) noexcept { NullRendererUnavailable(); }

void Context::SubmitParticleEmitters(std::span<const ParticleEmitterSubmission> /*submissions*/) noexcept { NullRendererUnavailable(); }

void Context::SubmitMeshParticleEmitters(std::span<const MeshParticleEmitterSubmission> /*submissions*/) noexcept { NullRendererUnavailable(); }

void Context::ClearImmediateDraws() noexcept { NullRendererUnavailable(); }

auto Context::RenderScene(const SceneView& /*view*/, const GraphicsSettings& /*settings*/) noexcept -> FrameOutcome<FrameSkipped> { NullRendererUnavailable(); }

void Context::SubmitUI(WindowID window, const UIDrawData& data, bool append) { NullRendererUnavailable(); }
bool Context::HasSubmittedUI(WindowID window) const noexcept { NullRendererUnavailable(); }
void Context::ClearSubmittedUI() noexcept { NullRendererUnavailable(); }
auto Context::RenderSubmittedUI(WindowID window, const FrameTarget& target) noexcept -> FrameOutcome<FrameSkipped> { NullRendererUnavailable(); }
auto FrameScope::RenderSubmittedUI(WindowID window, const FrameTarget& target) noexcept -> FrameOutcome<FrameSkipped> { NullRendererUnavailable(); }

auto Context::RenderUI(const UIView& /*view*/, UIDrawData /*uiData*/) noexcept -> FrameOutcome<FrameSkipped> { NullRendererUnavailable(); }

auto Context::EndFrame() noexcept -> FrameOutcome<PresentSuboptimal> { NullRendererUnavailable(); }

void Context::AbortFrame() noexcept { NullRendererUnavailable(); }


FrameScope::FrameScope(Context& rc) noexcept: _rc(&rc) { NullRendererUnavailable(); }

FrameScope::FrameScope(FrameScope&& other) noexcept: _rc(other._rc), _ended(other._ended) { NullRendererUnavailable(); }

auto FrameScope::operator=(FrameScope&& other) noexcept -> FrameScope& { NullRendererUnavailable(); }

FrameScope::~FrameScope() { NullRendererUnavailable(); }

void FrameScope::Cancel() noexcept { NullRendererUnavailable(); }

PreparedScene::PreparedScene(PreparedScene&& other) noexcept: _rc(other._rc), _frameSerial(other._frameSerial) { NullRendererUnavailable(); }

auto PreparedScene::operator=(PreparedScene&& other) noexcept -> PreparedScene& { NullRendererUnavailable(); }

auto FrameScope::PrepareScene(
    const Camera& /*cam*/, const FrameData& /*frame*/, const ZHLN::Mat4x4& /*shadowProjView*/, const SceneData& /*scene*/
) noexcept -> std::expected<PreparedScene, ErrorCode> { NullRendererUnavailable(); }

auto FrameScope::DispatchSimulations(const PreparedScene& /*prepared*/, float /*dt*/) noexcept -> RenderResult { NullRendererUnavailable(); }

auto FrameScope::RenderScene(
    const PreparedScene& /*prepared*/, const SceneView& /*view*/, const GraphicsSettings& /*settings*/
) noexcept -> FrameOutcome<FrameSkipped> { NullRendererUnavailable(); }

auto FrameScope::RenderUI(const UIView& view, UIDrawData uiData) noexcept -> FrameOutcome<FrameSkipped> { NullRendererUnavailable(); }

auto FrameScope::End() && noexcept -> FrameOutcome<PresentSuboptimal> { NullRendererUnavailable(); }

PipelineStatsCapture::PipelineStatsCapture(PipelineStatsCapture&& other) noexcept: _diagnostics(std::exchange(other._diagnostics, nullptr)) { NullRendererUnavailable(); }

auto PipelineStatsCapture::operator=(PipelineStatsCapture&& other) noexcept -> PipelineStatsCapture& { NullRendererUnavailable(); }

PipelineStatsCapture::~PipelineStatsCapture() noexcept { NullRendererUnavailable(); }

auto PipelineStatsCapture::Consume() noexcept -> GpuPipelineCounters { NullRendererUnavailable(); }

auto GetRenderGraphDump(AAMode /*currentMode*/) noexcept -> std::string_view { NullRendererUnavailable(); }

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

} // namespace ZHLN::Renderer
