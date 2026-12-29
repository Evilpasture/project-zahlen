// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Presentation/Target.hpp"
#include "Render/Context.hpp"
#include "Render/DeviceLoss.hpp"
#include "Render/FeatureBank.hpp"
#include "Render/Frame.hpp"
#include "Render/FrameExecution.hpp"
#include "Render/Pipelines/ComputeSim.hpp"
#include "Render/Pipelines/DeferredPBR.hpp"
#include "Render/Pipelines/UI.hpp"
#include "Render/PresentationState.hpp"
#include "Render/ResourceStore.hpp"
#include "Render/SceneBindings.hpp"
#include "Render/Session.hpp"
#include <Core/EngineLog.hpp>
#include <Core/Profiler.hpp>
#include <Render/Outcome.hpp>
#include <Render/SceneData.hpp>
#include <algorithm>
#include <atomic>
#include <ranges>
#include <string_view>
#include <utility>

namespace ZHLN::Renderer {

namespace {

auto GetFramebufferSizeImpl(const PresentationState& presentation) -> std::optional<Extent2D> {
    Extent2D size = presentation.presentationTarget.GetFramebufferExtent();
    if (size.width == 0 || size.height == 0) {
        return std::nullopt;
    }
    return size;
}

// One answer for the frame out of the per-window batch.
//
// Device loss outranks every other window's failure: it is the only one a
// caller can act on (recreate the device), and it explains the rest. After that
// the first failure in window order decides -- the batch is per window, but this
// entry point has always spoken for the frame, and one failure is enough to make
// the frame a failure. A frame in which every window merely presented, or was
// skipped, is a frame that went out; it reports Suboptimal only if some window
// asked for its swapchain to be rebuilt, which is what EndFrame meant before.
[[nodiscard]] auto SummarizePresentations(const PresentBatch& windows) noexcept -> FrameOutcome<PresentSuboptimal> {
    const auto deviceLost = std::ranges::find_if(windows.errors, [](const PresentFailure& failure) { return failure.error == FrameResult::DeviceLost; });
    if (deviceLost != windows.errors.end()) {
        return std::unexpected(deviceLost->error);
    }
    if (const auto* first = windows.FirstError(); first != nullptr) {
        return std::unexpected(first->error);
    }
    const bool rebuilt =
        std::ranges::any_of(windows.successes, [](const PresentOutcome& window) { return window.disposition == PresentDisposition::Suboptimal; });
    if (!rebuilt) {
        return std::optional<PresentSuboptimal> {};
    }
    return PresentSuboptimal {};
}

} // namespace

auto Context::BeginFrame() noexcept -> FrameOutcome<FrameScope> {
    if (IsLost()) {
        return std::unexpected(FrameResult::DeviceLost);
    }
    if (_session == nullptr || _released) {
        return std::optional<FrameScope> {};
    }
    auto opened = _session->BeginFrame();
    if (!opened) {
        NoteError(opened.error());
        return std::unexpected(opened.error());
    }
    if (!*opened) {
        return std::optional<FrameScope> {};
    }
    return FrameScope{*this};
}

auto Context::EndFrame() noexcept -> FrameOutcome<PresentSuboptimal> {
    if (IsLost()) {
        return std::unexpected(FrameResult::DeviceLost);
    }
    if (_session == nullptr || _released) {
        return std::optional<PresentSuboptimal> {};
    }
    struct EndFrameGuard {
        PresentationState* presentation;
        FrameExecution*    frame;
        explicit EndFrameGuard(PresentationState* presentationRef, FrameExecution* frameRef) noexcept: presentation(presentationRef), frame(frameRef) {
        }
        ~EndFrameGuard() noexcept {
            if (presentation != nullptr) {
                presentation->destinations.AbortRecordings();
                frame->frameOpen = false;
                frame->queues.Clear();
                frame->frameState.Reset();
                presentation->sceneTarget.reset();
                presentation->destinations.SetActive(0);
            }
        }
        EndFrameGuard(const EndFrameGuard&)                    = delete;
        auto operator=(const EndFrameGuard&) -> EndFrameGuard& = delete;
        EndFrameGuard(EndFrameGuard&&)                         = delete;
        auto operator=(EndFrameGuard&&) -> EndFrameGuard&      = delete;
    } frameGuard {&_session->presentation, &_session->frame};

    const uint32_t primarySlotBefore = _session->presentation.presenter.frameIndex;
    const auto     windows           = _session->presentation.PresentUsedWindows(_session->resources, _session->frame);
    auto           summary           = SummarizePresentations(windows);
    const bool     lostOnPresent     = !summary && IsDeviceLost(summary.error());
    if (_session->presentation.presenter.frameIndex == primarySlotBefore) {
        _session->presentation.presenter.AdvanceFrame();
    }

    _session->frame.frames.AdvanceJointRing();
    _session->resources.geometry.AdvanceUploadFrame();

    if (_session->bindings.submittedStaging) {
        if (lostOnPresent) {
            _session->bindings.submittedStaging->SkipWaitOnDestroy();
        } else {
            _session->bindings.submittedStaging->Wait();
        }
        _session->bindings.submittedStaging.reset();
    }

    _session->frame.accumulationHistory.Swap();

    std::swap(_session->frame.targets.Graph().shadowMap, _session->frame.targets.ShadowMapPrev());
    _session->frame.targets.SwapCascadeViews();

    if (!summary) {
        NoteError(summary.error());
    }
    return summary;
}

auto Context::MakeFrameTarget(const TargetKey& key) noexcept -> FrameTarget {
    return FrameTarget {key.renderer, key.frame, key.window, key.acquisition};
}

auto Context::UnpackFrameTarget(const FrameTarget& target) noexcept -> TargetKey {
    return TargetKey {
        .renderer    = target._renderer,
        .frame       = target._frame,
        .window      = target._window,
        .acquisition = target._acquisition,
        .texture     = target._texture,
        .valid       = target.IsValid(),
    };
}

auto Context::AcquireTarget(const PresentationTarget& target) noexcept -> FrameOutcome<FrameTarget> {
    if (IsLost()) {
        return std::unexpected(FrameResult::DeviceLost);
    }
    if (_session == nullptr || _released) {
        return std::optional<FrameTarget> {};
    }
    auto acquired = _session->AcquireTarget(target);
    if (!acquired) {
        NoteError(acquired.error());
        return std::unexpected(acquired.error());
    }
    if (!acquired->has_value()) {
        return std::optional<FrameTarget> {};
    }
    return MakeFrameTarget(**acquired);
}

auto Context::GetAcquiredTarget(const PresentationTarget& target) noexcept -> std::optional<FrameTarget> {
    auto key = _session->presentation.TargetAttachment(target, _session->frame);
    if (!key) {
        return std::nullopt;
    }
    return MakeFrameTarget(*key);
}

auto Context::ReleaseTarget(const PresentationTarget& target) noexcept -> std::expected<void, ErrorCode> {
    if (_session == nullptr || _released) {
        return {};
    }
    return _session->presentation.ReleaseTarget(target, _deviceLost, _deviceLostPolicy);
}

auto Context::CreateRenderTexture(Extent2D extent, TextureFormat format) -> std::expected<TextureID, ErrorCode> {
    auto created = _session->resources.CreateRenderTexture(extent, format);
    if (created && created->IsValid()) {
        _session->resources.virtualResources.RecordRenderTexture(*created, extent, format);
    }
    return created;
}

void Context::DestroyRenderTexture(TextureID handle) noexcept {
    if (IsInert()) {
        return;
    }
    if (_session->resources.DestroyRenderTexture(handle)) {
        _session->resources.virtualResources.EraseTexture(handle);
    } else {
        _session->resources.virtualResources.MarkTextureExternalReleased(handle);
    }
}

auto Context::RenderScene(const SceneView& view, const GraphicsSettings& settings) noexcept -> FrameOutcome<FrameSkipped> {
    auto resolved = _session->presentation.ResolveTarget(UnpackFrameTarget(view.target), _session->frame, _session->resources);
    if (!resolved) {
        return std::unexpected(resolved.error());
    }
    const VkCommandBuffer cmd = resolved->recorder.Handle();
    _session->presentation.destinations.SetActive(resolved->window.id);
    _session->presentation.sceneTarget = resolved->image;
    _session->frame.settings    = settings;

    auto frame = _session->CurrentFrame();
    Pipelines::DeferredPBR::Execute(frame, cmd, view, settings);

    _session->presentation.sceneTarget.reset();
    resolved->layout                         = Vk::AttachmentLayout::ColorAttachment;
    resolved->drawn                          = true;
    _session->device.diagnostics.warnedUnwrittenTarget = false;
    return std::optional<FrameSkipped> {};
}

void Context::SubmitUI(WindowID window, const UIDrawData& data, bool append) {
    if (!append)
        std::erase_if(_session->presentation.submittedUI, [window](const auto& value) { return value.window == window; });
    if (data.Empty() || data.positions.size() != data.surfaces.size())
        return;
    for (const auto& batch: data.batches) {
        if (batch.vertexStart > data.positions.size() || batch.vertexCount > data.positions.size() - batch.vertexStart)
            return;
    }
    _session->presentation.submittedUI.push_back(
        {window, {data.batches.begin(), data.batches.end()}, {data.positions.begin(), data.positions.end()}, {data.surfaces.begin(), data.surfaces.end()}}
    );
}
bool Context::HasSubmittedUI(WindowID window) const noexcept {
    return std::ranges::any_of(_session->presentation.submittedUI, [window](const auto& value) { return value.window == window; });
}
void Context::ClearSubmittedUI() noexcept {
    if (_session == nullptr || _released) {
        return;
    }
    _session->presentation.submittedUI.clear();
}
auto Context::RenderSubmittedUI(WindowID window, const FrameTarget& target) noexcept -> FrameOutcome<FrameSkipped> {
    for (const auto& data: _session->presentation.submittedUI) {
        if (data.window != window)
            continue;
        const auto drawn = RenderUI(
            UIView {.viewport = {}, .target = target, .frameIndex = GetFrameIndex()},
            UIDrawData {.batches = data.batches, .positions = data.positions, .surfaces = data.surfaces}
        );
        if (!drawn)
            return std::unexpected(drawn.error());
    }
    return std::optional<FrameSkipped> {};
}
auto FrameScope::RenderSubmittedUI(WindowID window, const FrameTarget& target) noexcept -> FrameOutcome<FrameSkipped> {
    if (_rc == nullptr)
        return std::optional<FrameSkipped> {};
    return _rc->RenderSubmittedUI(window, target);
}

auto Context::RenderUI(const UIView& view, UIDrawData uiData) noexcept -> FrameOutcome<FrameSkipped> {
    auto frame = _session->CurrentFrame();
    return Pipelines::UI::Execute(frame, view, uiData, UnpackFrameTarget(view.target));
}

auto Context::DispatchSimulations(float dt) noexcept -> RenderResult {
    auto frame = _session->CurrentFrame();
    return Pipelines::ComputeSim::Submit(frame, dt);
}

void Context::ApplySimulationData(const SceneData& scene) noexcept {
    for (const ParticleEmitterSubmission& em: scene.particleEmitters) {
        SubmitParticleEmitter(em.emitterId, em.maxParticles, em.desc, em.texture, em.additive);
    }
    for (const MeshParticleEmitterSubmission& em: scene.meshParticleEmitters) {
        SubmitMeshParticleEmitter(em.emitterId, em.maxParticles, em.desc, em.mesh, em.mat);
    }
}

void Context::ApplyDrawData(const SceneData& scene) noexcept {
    _session->frame.pendingLines = std::span<const LineSegment> {scene.lines.data(), scene.lines.size()};
    for (const BillboardBatch& batch: scene.billboards) {
        DrawBillboards(batch.texture, std::span<const BillboardQuad> {batch.quads.data(), batch.quads.size()}, batch.additive);
    }
    if (!scene.debugTriPositions.empty()) {
        constexpr MaterialID kPhysicsDebugMaterialID = HashMaterialID("builtin_physics_debug_solid_material");
        Material             mat {};
        if (auto existing = GetGPUMaterial(kPhysicsDebugMaterialID)) {
            mat = *existing;
        } else if (auto created = CreateMaterial(MaterialBuildDesc::Transparent({1.0f, 1.0f, 1.0f, 1.0f}, 0.1f, true))) {
            mat = *created;
            RegisterGPUMaterial(kPhysicsDebugMaterialID, mat);
        } else {
            return;
        }
        DrawDebugTriangles(
            std::span<const VertexPosition> {scene.debugTriPositions.data(), scene.debugTriPositions.size()},
            std::span<const VertexSurface> {scene.debugTriSurfaces.data(), scene.debugTriSurfaces.size()}, mat
        );
    }
}

void Context::AbortFrame() noexcept {
    if (!_session || _released) {
        return;
    }
    _session->presentation.destinations.AbortRecordings();
    _session->frame.frameOpen    = false;
    _session->frame.pendingLines = {};
    _session->frame.queues.Clear();
    _session->frame.frameState.Reset();
    _session->presentation.sceneTarget.reset();
    _session->presentation.destinations.SetActive(0);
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

PreparedScene::PreparedScene(PreparedScene&& other) noexcept: _rc(other._rc), _frameSerial(other._frameSerial) {
    other._rc          = nullptr;
    other._frameSerial = 0;
}

auto PreparedScene::operator=(PreparedScene&& other) noexcept -> PreparedScene& {
    if (this != &other) {
        _rc                = other._rc;
        _frameSerial       = other._frameSerial;
        other._rc          = nullptr;
        other._frameSerial = 0;
    }
    return *this;
}

auto FrameScope::PrepareScene(
    const Camera& cam, const FrameData& frame, const ZHLN::Mat4x4& shadowProjView, const SceneData& scene
) noexcept -> std::expected<PreparedScene, ErrorCode> {
    if (_rc == nullptr) {
        return std::unexpected(ScenePrepareError::RendererUnavailable);
    }
    auto frameSerial = _rc->PrepareScene(cam, frame, shadowProjView, std::span<const Render::Light> {scene.lights.data(), scene.lights.size()}, scene.dt);
    if (!frameSerial) {
        return std::unexpected(frameSerial.error());
    }
    return PreparedScene {_rc, *frameSerial};
}

auto FrameScope::DispatchSimulations(const PreparedScene& prepared, const SceneData& scene, float dt) noexcept -> RenderResult {
    if (_rc == nullptr) {
        return {};
    }
    if (prepared._rc != _rc || prepared._frameSerial != _rc->GetFrameSerial()) {
        return std::unexpected(ScenePrepareError::InvalidPreparedScene);
    }
    _rc->ApplySimulationData(scene);
    return _rc->DispatchSimulations(dt);
}

auto FrameScope::RenderScene(
    const PreparedScene& prepared, const SceneView& view, const GraphicsSettings& settings, const SceneData& scene
) noexcept -> FrameOutcome<FrameSkipped> {
    if (_rc == nullptr) {
        return FrameSkipped {};
    }
    if (prepared._rc != _rc || prepared._frameSerial != _rc->GetFrameSerial()) {
        return std::unexpected(ScenePrepareError::InvalidPreparedScene);
    }
    _rc->ApplyDrawData(scene);
    return _rc->RenderScene(view, settings);
}

auto FrameScope::RenderUI(const UIView& view, UIDrawData uiData) noexcept -> FrameOutcome<FrameSkipped> {
    if (_rc == nullptr) {
        return FrameSkipped {};
    }
    return _rc->RenderUI(view, uiData);
}

auto FrameScope::End() && noexcept -> FrameOutcome<PresentSuboptimal> {
    if (_rc == nullptr || _ended) {
        return {};
    }
    _ended = true;
    return _rc->EndFrame();
}


auto Context::GetFramebufferSize() const -> std::optional<Extent2D> {
    return GetFramebufferSizeImpl(_session->presentation);
}

} // namespace ZHLN::Renderer
