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
#include <Zahlen/Math/Math3D.hpp>
#include <algorithm>
#include <cmath>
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

[[nodiscard]] auto IsFiniteVec3(const FVec3& v) noexcept -> bool {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

// Camera-facing ribbon extrusion, moved here from the old Engine debug
// adapter: at each point the side vector is tangent x (camera - point),
// flipped to stay continuous along the strip, falling back to world-up then
// world-x when the camera looks straight down the tangent. Emits two
// triangles per segment with linearly interpolated surface colors. The
// camera is the rendered view's world position -- the adapter resolved the
// primary camera at submit time, which went stale and was wrong for every
// non-primary view.
void ExtrudeRibbon(
    std::span<const FVec3> points, const FVec4& colorStart, const FVec4& colorEnd, float width,
    const FVec3& cameraPos, Array<VertexPosition>& positions, Array<VertexSurface>& surfaces
) noexcept {
    if (points.size() < 2 || !std::isfinite(width) || width <= 0.0f) {
        return;
    }
    constexpr float kEpsSq    = 1e-12f;
    const float     halfWidth = width * 0.5f;
    const size_t    count     = points.size();

    auto computeTangent = [&](size_t i) noexcept -> std::optional<FVec3> {
        const FVec3& point = points[i];
        FVec3        accum {0.0f, 0.0f, 0.0f};
        bool         hasPrevSeg = false;
        bool         hasNextSeg = false;
        FVec3        nextUnit {0.0f, 0.0f, 0.0f};
        for (size_t j = i; j > 0; --j) {
            const FVec3& q = points[j - 1];
            if (!IsFiniteVec3(q)) {
                break;
            }
            const FVec3 d = point - q;
            if (d.LengthSquared() > kEpsSq) {
                accum      = accum + d.Normalized();
                hasPrevSeg = true;
                break;
            }
        }
        for (size_t j = i + 1; j < count; ++j) {
            const FVec3& q = points[j];
            if (!IsFiniteVec3(q)) {
                break;
            }
            const FVec3 d = q - point;
            if (d.LengthSquared() > kEpsSq) {
                nextUnit   = d.Normalized();
                accum      = accum + nextUnit;
                hasNextSeg = true;
                break;
            }
        }
        if (!hasPrevSeg && !hasNextSeg) {
            return std::nullopt;
        }
        if (accum.LengthSquared() > kEpsSq) {
            return accum.Normalized();
        }
        return hasNextSeg ? std::optional<FVec3>(nextUnit) : std::nullopt;
    };

    const float invSpan = 1.0f / static_cast<float>(count - 1);
    bool        hasPrev = false;
    FVec3       prevPoint {0.0f, 0.0f, 0.0f};
    FVec3       prevSide {0.0f, 0.0f, 0.0f};
    VertexPosition prevLeft {};
    VertexPosition prevRight {};
    VertexSurface  prevSurfLeft {};
    VertexSurface  prevSurfRight {};

    for (size_t i = 0; i < count; ++i) {
        const FVec3& point = points[i];
        if (!IsFiniteVec3(point)) {
            hasPrev = false;
            continue;
        }
        if (hasPrev && (point - prevPoint).LengthSquared() <= kEpsSq) {
            continue;
        }
        const auto tangent = computeTangent(i);
        if (!tangent) {
            hasPrev = false;
            continue;
        }

        const FVec3 candidate = Cross(*tangent, cameraPos - point);
        FVec3       side;
        if (candidate.LengthSquared() > kEpsSq) {
            side = candidate.Normalized();
        } else {
            const FVec3 upCross = Cross(*tangent, FVec3 {0.0f, 1.0f, 0.0f});
            side = (upCross.LengthSquared() > kEpsSq ? upCross : Cross(*tangent, FVec3 {1.0f, 0.0f, 0.0f})).Normalized();
        }
        if (hasPrev && Dot(side, prevSide) < 0.0f) {
            side = FVec3 {-side.x, -side.y, -side.z};
        }

        const float     t     = static_cast<float>(i) * invSpan;
        const PackedRGBA8 color = Math::PackColor(
            colorStart.x + (colorEnd.x - colorStart.x) * t,
            colorStart.y + (colorEnd.y - colorStart.y) * t,
            colorStart.z + (colorEnd.z - colorStart.z) * t,
            colorStart.w + (colorEnd.w - colorStart.w) * t
        );
        const FVec3          offset       = side * halfWidth;
        const VertexPosition currLeft     = VertexPosition {.position = {point.x - offset.x, point.y - offset.y, point.z - offset.z}};
        const VertexPosition currRight    = VertexPosition {.position = {point.x + offset.x, point.y + offset.y, point.z + offset.z}};
        const VertexSurface  currSurfLeft {.uv = Math::PackUV(t, 0.0f), .color = color, .uv1 = {}};
        const VertexSurface  currSurfRight {.uv = Math::PackUV(t, 1.0f), .color = color, .uv1 = {}};

        if (hasPrev) {
            positions.push_back(prevLeft);
            positions.push_back(prevRight);
            positions.push_back(currRight);
            positions.push_back(prevLeft);
            positions.push_back(currRight);
            positions.push_back(currLeft);

            surfaces.push_back(prevSurfLeft);
            surfaces.push_back(prevSurfRight);
            surfaces.push_back(currSurfRight);
            surfaces.push_back(prevSurfLeft);
            surfaces.push_back(currSurfRight);
            surfaces.push_back(currSurfLeft);
        }

        prevPoint     = point;
        prevSide      = side;
        prevLeft      = currLeft;
        prevRight     = currRight;
        prevSurfLeft  = currSurfLeft;
        prevSurfRight = currSurfRight;
        hasPrev       = true;
    }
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
        FeatureBank*       features;
        explicit EndFrameGuard(PresentationState* presentationRef, FrameExecution* frameRef, FeatureBank* featuresRef) noexcept: presentation(presentationRef), frame(frameRef), features(featuresRef) {
        }
        ~EndFrameGuard() noexcept {
            if (presentation != nullptr) {
                presentation->destinations.AbortRecordings();
                frame->EndFrame();
                if (features != nullptr) {
                    features->transientDraws.Clear();
                }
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
    } frameGuard {&_session->presentation, &_session->frame, &_session->features};

    const uint32_t primarySlotBefore = _session->presentation.presenter.frameIndex;
    const auto     windows           = _session->presentation.PresentUsedWindows(_session->resources.geometry, _session->frame.frameState.computeSubmitted);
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
    auto key = _session->presentation.TargetAttachment(target, _session->frame.FrameOpen(), _session->frame.FrameSerial());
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
    auto resolved = _session->presentation.ResolveTarget(
        UnpackFrameTarget(view.target), _session->frame.FrameOpen(), _session->frame.FrameSerial(), _session->resources
    );
    if (!resolved) {
        return std::unexpected(resolved.error());
    }
    const VkCommandBuffer cmd = resolved->recorder.Handle();
    _session->presentation.destinations.SetActive(resolved->window.id);
    _session->presentation.sceneTarget = resolved->image;
    _session->frame.settings    = settings;

    // Flush this frame's transient immediate geometry before recording (see
    // Features/TransientDraw.hpp): ribbons extrude against this view's camera
    // into the same triangle queues the host filled, then billboards and the
    // accumulated triangles draw once. Each queue drains here -- nothing
    // submitted carries into a later frame. Lines drain in PrepareSceneFrame
    // during the Execute below; emitter submissions drained at dispatch.
    auto& transient = _session->features.transientDraws;
    for (const auto& ribbon : transient.ribbons) {
        ExtrudeRibbon(ribbon.points, ribbon.colorStart, ribbon.colorEnd, ribbon.width,
                      view.worldPosition, transient.triPositions, transient.triSurfaces);
    }
    transient.ribbons.clear();
    for (const auto& batch : transient.billboards) {
        _session->frame.DrawBillboards(batch.texture, std::span<const BillboardQuad> {batch.quads.data(), batch.quads.size()}, batch.additive);
    }
    transient.billboards.clear();
    if (!transient.triPositions.empty()) {
        _session->frame.DrawDebugTriangles(
            std::span<const VertexPosition> {transient.triPositions.data(), transient.triPositions.size()},
            std::span<const VertexSurface> {transient.triSurfaces.data(), transient.triSurfaces.size()},
            _session->features.debugMaterial
        );
    }
    transient.triPositions.clear();
    transient.triSurfaces.clear();

    auto frame = _session->CurrentFrame();
    Pipelines::DeferredPBR::Execute(frame, cmd, view, settings);

    _session->presentation.sceneTarget.reset();
    resolved->layout                         = Vk::AttachmentLayout::ColorAttachment;
    resolved->drawn                          = true;
    _session->device.ResetUnwrittenTargetWarning();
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
    return Pipelines::UI::Execute(
        _session->presentation, _session->frame.FrameOpen(), _session->frame.FrameSerial(), _session->resources, _session->features.uiRenderer,
        _session->device.diagnostics, view, uiData, UnpackFrameTarget(view.target)
    );
}

auto Context::DispatchSimulations(float dt) noexcept -> RenderResult {
    auto frame = _session->CurrentFrame();
    // Emitter submissions queued since the last dispatch are this frame's
    // persistent-emitter inputs (see Features/TransientDraw.hpp).
    const auto& transient = _session->features.transientDraws;
    for (const ParticleEmitterSubmission& em : transient.particleEmitters) {
        _session->frame.SubmitParticleEmitter(em.emitterId, em.maxParticles, em.desc, em.texture, em.additive);
    }
    for (const MeshParticleEmitterSubmission& em : transient.meshParticleEmitters) {
        _session->frame.SubmitMeshParticleEmitter(em.emitterId, em.maxParticles, em.desc, em.mesh, em.mat);
    }
    return Pipelines::ComputeSim::Submit(frame, dt);
}

void Context::AddLines(std::span<const LineSegment> lines) noexcept {
    _session->AddLines(lines);
}

void Context::AddRibbons(std::span<const TransientRibbon> ribbons) noexcept {
    _session->AddRibbons(ribbons);
}

void Context::AddBillboards(TextureID texture, std::span<const BillboardQuad> quads, bool additive) noexcept {
    _session->AddBillboards(texture, quads, additive);
}

void Context::AddTriangles(std::span<const VertexPosition> positions, std::span<const VertexSurface> surfaces) noexcept {
    _session->AddTriangles(positions, surfaces);
}

void Context::SubmitParticleEmitters(std::span<const ParticleEmitterSubmission> submissions) noexcept {
    _session->SubmitParticleEmitters(submissions);
}

void Context::SubmitMeshParticleEmitters(std::span<const MeshParticleEmitterSubmission> submissions) noexcept {
    _session->SubmitMeshParticleEmitters(submissions);
}

void Context::ClearImmediateDraws() noexcept {
    _session->ClearImmediateDraws();
}

void Context::AbortFrame() noexcept {
    if (!_session || _released) {
        return;
    }
    _session->presentation.destinations.AbortRecordings();
    _session->frame.EndFrame();
    _session->features.transientDraws.Clear();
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

auto FrameScope::DispatchSimulations(const PreparedScene& prepared, float dt) noexcept -> RenderResult {
    if (_rc == nullptr) {
        return {};
    }
    if (prepared._rc != _rc || prepared._frameSerial != _rc->GetFrameSerial()) {
        return std::unexpected(ScenePrepareError::InvalidPreparedScene);
    }
    return _rc->DispatchSimulations(dt);
}

auto FrameScope::RenderScene(
    const PreparedScene& prepared, const SceneView& view, const GraphicsSettings& settings
) noexcept -> FrameOutcome<FrameSkipped> {
    if (_rc == nullptr) {
        return FrameSkipped {};
    }
    if (prepared._rc != _rc || prepared._frameSerial != _rc->GetFrameSerial()) {
        return std::unexpected(ScenePrepareError::InvalidPreparedScene);
    }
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
