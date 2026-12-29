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
    if (_device == nullptr || _released) {
        return std::optional<FrameScope> {};
    }
    auto&          primarySync = _presentation->presenter.sync;
    const uint32_t slot        = _presentation->presenter.frameIndex;

    if (auto res = primarySync.WaitSlotIdle(slot); !res) {
        NoteError(res.error());
        return std::unexpected(res.error());
    }
    for (auto& dest: _presentation->destinations.Windows()) {
        if (dest.IsPrimary()) {
            continue;
        }
        auto& sess = dest.Presenter();
        if (auto res = sess.sync.WaitSlotIdle(sess.frameIndex); !res) {
            NoteError(res.error());
            return std::unexpected(res.error());
        }
    }

    // WaitSlotIdle above proves CurrentJointBuffer() is GPU-idle: safe to
    // reset retiring joint ranges in it (once per frame, one Map total).
    ClearRetiringJointRanges();

    auto& submittedStaging = _bindings->submittedStaging;
    auto& frame_index      = _presentation->presenter.frameIndex;
    auto& deletionQueue    = _device->deletionQueue;
    if (submittedStaging) {
        submittedStaging->Wait();
        submittedStaging.reset();
    }

    deletionQueue.BeginFrame(frame_index);
    _resources->textureManager.BeginFrame(frame_index);
    _frame->frameOpen = true;
    // Open the frame's descriptor-heap transaction; the previous one closes as the
    // new token replaces it.
    _bindings->heapFrame = _bindings->heapManager.BeginFrameScope(frame_index);
    _features->uiRenderer.BeginFrame();

    float timestampPeriod = _device->ctx.PhysicalInfo().properties.properties.limits.timestampPeriod;
    _device->diagnostics.gpuProfiler.RetrieveResults(frame_index, timestampPeriod, [](std::string_view name, float durationMS) -> void {
        CPUProfiler::Record(name, durationMS);
    });

    _device->diagnostics.gpuProfiler.RetrievePipelineStats(frame_index, [this](std::string_view, const Profiler::PipelineStats& stats) -> void {
        auto& acc = _device->diagnostics.pendingPipelineCounters;
        acc.iaPrimitives += stats.iaPrimitives;
        acc.vsInvocations += stats.vsInvocations;
        acc.clipperInvocations += stats.clipperInvocations;
        acc.clipperPrimitivesOut += stats.clipperPrimitivesOut;
        acc.gsInvocations += stats.gsInvocations;
        acc.gsPrimitives += stats.gsPrimitives;
        acc.fsInvocations += stats.fsInvocations;
        acc.csInvocations += stats.csInvocations;
        acc.taskInvocations += stats.taskInvocations;
        acc.meshInvocations += stats.meshInvocations;
    });

    // compute timeline is now stepped on-demand in PrepareComputeSubmit()

    _device->diagnostics.gpuProfiler.Reset(frame_index);
    if (auto reset = _frame->computePools[frame_index].Reset(); !reset) [[unlikely]] {
        _frame->frameOpen = false;
        NoteError(reset.error());
        return std::unexpected(AsFrameError(reset.error()));
    }
    if (auto reset = _frame->parallelRecorders[frame_index].Reset(); !reset) [[unlikely]] {
        _frame->frameOpen = false;
        NoteError(reset.error());
        return std::unexpected(AsFrameError(reset.error()));
    }

    for (auto& worker: _frame->workerCmds) {
        worker.cmdCount[frame_index].store(0, std::memory_order::relaxed);
        if (auto reset = worker.pools[frame_index].Reset(); !reset) [[unlikely]] {
            _frame->frameOpen = false;
            NoteError(reset.error());
            return std::unexpected(AsFrameError(reset.error()));
        }
    }

    _presentation->destinations.BeginFrame();
    ++_frame->frameSerial;
    _frame->EvictInactiveEmitters();
    // Slab blocks retired more than a full in-flight window ago are complete:
    // every slot that could still be reading them has been waited by now.
    _device->SweepDynamic(_frame->frameSerial > Vk::kFramesInFlight ? _frame->frameSerial - Vk::kFramesInFlight : 0);

    _frame->billboardSerial = 0;
    _frame->frameState.Reset();
    _presentation->sceneTarget.reset();

    auto& resized = _frame->frameState.resized;
    if (resized) {
        auto fbSize = GetFramebufferSize();
        if (!fbSize.has_value()) {
            return std::optional<FrameScope> {};
        }

        VkExtent2D ext = {.width = fbSize->width, .height = fbSize->height};

        if (!_frame->RecreateTargets(*_features, ext)) {
            return std::unexpected(FrameResult::TargetRecreationFailed);
        }

        resized = false;
    }

    return FrameScope{*this};
}
auto Context::EndFrame() noexcept -> FrameOutcome<PresentSuboptimal> {
    if (IsLost()) {
        return std::unexpected(FrameResult::DeviceLost);
    }
    if (_device == nullptr || _released) {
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
    } frameGuard {_presentation.get(), _frame.get()};

    const uint32_t primarySlotBefore = _presentation->presenter.frameIndex;
    const auto     windows           = _presentation->PresentUsedWindows(*_resources, *_frame);
    auto           summary           = SummarizePresentations(windows);
    const bool     lostOnPresent     = !summary && IsDeviceLost(summary.error());
    if (_presentation->presenter.frameIndex == primarySlotBefore) {
        _presentation->presenter.AdvanceFrame();
    }

    _frame->frames.AdvanceJointRing();
    _resources->geometry.AdvanceUploadFrame();

    if (_bindings->submittedStaging) {
        if (lostOnPresent) {
            _bindings->submittedStaging->SkipWaitOnDestroy();
        } else {
            _bindings->submittedStaging->Wait();
        }
        _bindings->submittedStaging.reset();
    }

    _frame->accumulationHistory.Swap();

    std::swap(_frame->targets.Graph().shadowMap, _frame->targets.ShadowMapPrev());
    _frame->targets.SwapCascadeViews();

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
    if (_device == nullptr || _released) {
        return std::optional<FrameTarget> {};
    }
    const Frame frame {*_frame, *_features, _presentation->presenter.frameIndex};
    auto acquired = _presentation->AcquireTarget(target, *_bindings, _frame->frameOpen, _frame->frameSerial, frame.AddressBlock());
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
    auto key = _presentation->TargetAttachment(target, *_frame);
    if (!key) {
        return std::nullopt;
    }
    return MakeFrameTarget(*key);
}

auto Context::ReleaseTarget(const PresentationTarget& target) noexcept -> std::expected<void, ErrorCode> {
    if (_device == nullptr || _released) {
        return {};
    }
    return _presentation->ReleaseTarget(target, _deviceLost, _deviceLostPolicy);
}

auto Context::CreateRenderTexture(Extent2D extent, TextureFormat format) -> std::expected<TextureID, ErrorCode> {
    auto created = _resources->CreateRenderTexture(extent, format);
    if (created && created->IsValid()) {
        _resources->virtualResources.RecordRenderTexture(*created, extent, format);
    }
    return created;
}

void Context::DestroyRenderTexture(TextureID handle) noexcept {
    if (IsInert()) {
        return;
    }
    if (_resources->DestroyRenderTexture(handle)) {
        _resources->virtualResources.EraseTexture(handle);
    } else {
        _resources->virtualResources.MarkTextureExternalReleased(handle);
    }
}

auto Context::RenderScene(const SceneView& view, const GraphicsSettings& settings) noexcept -> FrameOutcome<FrameSkipped> {
    auto resolved = _presentation->ResolveTarget(UnpackFrameTarget(view.target), *_frame, *_resources);
    if (!resolved) {
        return std::unexpected(resolved.error());
    }
    const VkCommandBuffer cmd = resolved->recorder.Handle();
    _presentation->destinations.SetActive(resolved->window.id);
    _presentation->sceneTarget = resolved->image;
    _frame->settings    = settings;

    Frame frame {*_frame, *_features, _presentation->presenter.frameIndex};
    Pipelines::DeferredPBR::Execute(frame, cmd, view, settings);

    _presentation->sceneTarget.reset();
    resolved->layout                         = Vk::AttachmentLayout::ColorAttachment;
    resolved->drawn                          = true;
    _device->diagnostics.warnedUnwrittenTarget = false;
    return std::optional<FrameSkipped> {};
}

void Context::SubmitUI(WindowID window, const UIDrawData& data, bool append) {
    if (!append)
        std::erase_if(_presentation->submittedUI, [window](const auto& value) { return value.window == window; });
    if (data.Empty() || data.positions.size() != data.surfaces.size())
        return;
    for (const auto& batch: data.batches) {
        if (batch.vertexStart > data.positions.size() || batch.vertexCount > data.positions.size() - batch.vertexStart)
            return;
    }
    _presentation->submittedUI.push_back(
        {window, {data.batches.begin(), data.batches.end()}, {data.positions.begin(), data.positions.end()}, {data.surfaces.begin(), data.surfaces.end()}}
    );
}
bool Context::HasSubmittedUI(WindowID window) const noexcept {
    return std::ranges::any_of(_presentation->submittedUI, [window](const auto& value) { return value.window == window; });
}
void Context::ClearSubmittedUI() noexcept {
    if (_device == nullptr || _released) {
        return;
    }
    _presentation->submittedUI.clear();
}
auto Context::RenderSubmittedUI(WindowID window, const FrameTarget& target) noexcept -> FrameOutcome<FrameSkipped> {
    for (const auto& data: _presentation->submittedUI) {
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
    Frame frame {*_frame, *_features, _presentation->presenter.frameIndex};
    return Pipelines::UI::Execute(frame, view, uiData, UnpackFrameTarget(view.target));
}

auto Context::DispatchSimulations(float dt) noexcept -> RenderResult {
    Frame frame {*_frame, *_features, _presentation->presenter.frameIndex};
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
    _frame->pendingLines = std::span<const LineSegment> {scene.lines.data(), scene.lines.size()};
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
    if (!_device || _released) {
        return;
    }
    _presentation->destinations.AbortRecordings();
    _frame->frameOpen    = false;
    _frame->pendingLines = {};
    _frame->queues.Clear();
    _frame->frameState.Reset();
    _presentation->sceneTarget.reset();
    _presentation->destinations.SetActive(0);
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
    return GetFramebufferSizeImpl(*_presentation);
}

} // namespace ZHLN::Renderer
