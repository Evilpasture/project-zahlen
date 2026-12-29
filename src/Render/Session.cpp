// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Presentation/Target.hpp"
#include "Render/Session.hpp"
#include "Render/DeviceLoss.hpp"
#include <Core/Profiler.hpp>
#include <atomic>
#include <utility>
#include <string_view>

namespace ZHLN::Renderer {

void Session::AddLines(std::span<const LineSegment> lines) noexcept {
    for (const LineSegment& line : lines) {
        features.transientDraws.lines.push_back(line);
    }
}

void Session::AddRibbons(std::span<const TransientRibbon> ribbons) noexcept {
    for (const TransientRibbon& ribbon : ribbons) {
        features.transientDraws.ribbons.push_back(ribbon);
    }
}

void Session::AddBillboards(TextureID texture, std::span<const BillboardQuad> quads, bool additive) noexcept {
    BillboardBatch batch {.texture = texture, .additive = additive};
    batch.quads.assign(quads.begin(), quads.end());
    features.transientDraws.billboards.push_back(std::move(batch));
}

void Session::AddTriangles(std::span<const VertexPosition> positions, std::span<const VertexSurface> surfaces) noexcept {
    features.transientDraws.triPositions.insert(features.transientDraws.triPositions.end(), positions.begin(), positions.end());
    features.transientDraws.triSurfaces.insert(features.transientDraws.triSurfaces.end(), surfaces.begin(), surfaces.end());
}

void Session::SubmitParticleEmitters(std::span<const ParticleEmitterSubmission> submissions) noexcept {
    for (const ParticleEmitterSubmission& submission : submissions) {
        features.transientDraws.particleEmitters.push_back(submission);
    }
}

void Session::SubmitMeshParticleEmitters(std::span<const MeshParticleEmitterSubmission> submissions) noexcept {
    for (const MeshParticleEmitterSubmission& submission : submissions) {
        features.transientDraws.meshParticleEmitters.push_back(submission);
    }
}

void Session::ClearImmediateDraws() noexcept {
    features.transientDraws.Clear();
}



auto Session::BeginFrame() noexcept -> std::expected<bool, ErrorCode> {
    auto&          primarySync = presentation.presenter.sync;
    const uint32_t slot        = presentation.presenter.frameIndex;

    if (auto res = primarySync.WaitSlotIdle(slot); !res) {
        return std::unexpected(res.error());
    }
    for (auto& dest: presentation.destinations.Windows()) {
        if (dest.IsPrimary()) {
            continue;
        }
        auto& sess = dest.Presenter();
        if (auto res = sess.sync.WaitSlotIdle(sess.frameIndex); !res) {
            return std::unexpected(res.error());
        }
    }

    // WaitSlotIdle above proves CurrentJointBuffer() is GPU-idle: safe to
    // reset retiring joint ranges in it (once per frame, one Map total).
    ClearRetiringJointRanges();

    auto& submittedStaging = bindings.submittedStaging;
    auto& frame_index      = presentation.presenter.frameIndex;
    auto& deletionQueue    = device.deletionQueue;
    if (submittedStaging) {
        submittedStaging->Wait();
        submittedStaging.reset();
    }

    deletionQueue.BeginFrame(frame_index);
    resources.textureManager.BeginFrame(frame_index);
    frame.frameOpen = true;
    // Open the frame's descriptor-heap transaction; the previous one closes as the
    // new token replaces it.
    bindings.heapFrame = bindings.heapManager.BeginFrameScope(frame_index);
    features.uiRenderer.BeginFrame();

    float timestampPeriod = device.ctx.PhysicalInfo().properties.properties.limits.timestampPeriod;
    device.diagnostics.gpuProfiler.RetrieveResults(frame_index, timestampPeriod, [](std::string_view name, float durationMS) -> void {
        CPUProfiler::Record(name, durationMS);
    });

    device.diagnostics.gpuProfiler.RetrievePipelineStats(frame_index, [this](std::string_view, const Profiler::PipelineStats& stats) -> void {
        auto& acc = device.diagnostics.pendingPipelineCounters;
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

    device.diagnostics.gpuProfiler.Reset(frame_index);
    if (auto reset = frame.computePools[frame_index].Reset(); !reset) [[unlikely]] {
        frame.frameOpen = false;
        return std::unexpected(AsFrameError(reset.error()));
    }
    if (auto reset = frame.parallelRecorders[frame_index].Reset(); !reset) [[unlikely]] {
        frame.frameOpen = false;
        return std::unexpected(AsFrameError(reset.error()));
    }

    for (auto& worker: frame.workerCmds) {
        worker.cmdCount[frame_index].store(0, std::memory_order::relaxed);
        if (auto reset = worker.pools[frame_index].Reset(); !reset) [[unlikely]] {
            frame.frameOpen = false;
            return std::unexpected(AsFrameError(reset.error()));
        }
    }

    presentation.destinations.BeginFrame();
    ++frame.frameSerial;
    frame.EvictInactiveEmitters();
    // Slab blocks retired more than a full in-flight window ago are complete:
    // every slot that could still be reading them has been waited by now.
    device.SweepDynamic(frame.frameSerial > Vk::kFramesInFlight ? frame.frameSerial - Vk::kFramesInFlight : 0);

    frame.billboardSerial = 0;
    frame.frameState.Reset();
    presentation.sceneTarget.reset();

    auto& resized = frame.frameState.resized;
    if (resized) {
        const Extent2D fbSize = presentation.presentationTarget.GetFramebufferExtent();
        if (fbSize.width == 0 || fbSize.height == 0) {
            return false;
        }

        VkExtent2D ext = {.width = fbSize.width, .height = fbSize.height};

        if (!frame.RecreateTargets(features, ext)) {
            return std::unexpected(FrameResult::TargetRecreationFailed);
        }

        resized = false;
    }

    return true;
}

auto Session::AcquireTarget(const PresentationTarget& target) noexcept -> FrameOutcome<TargetKey> {
    return presentation.AcquireTarget(target, frame, CurrentFrame().AddressBlock());
}

void Session::Release(bool shouldDrain) noexcept {
    if (device.ctx.Device() != VK_NULL_HANDLE) {
        presentation.DestroyDestinations(shouldDrain);
    }
    frame.Release();
    features.Release();
    resources.Release();
    bindings.Release(shouldDrain);
    device.Release(shouldDrain);
}

void Session::ClearRetiringJointRanges() noexcept {
    auto& allocator = resources.jointAllocator;
    if (!allocator.HasRetiring()) return;
    auto& buffer = frame.frames.CurrentJointBuffer();
    if (buffer.Size() == 0) return;
    // CurrentJointBuffer() is GPU-idle here (BeginFrame's WaitSlotIdle):
    // map it once and reset every retiring range not yet cleared in it.
    auto mapped = buffer.Map(device.allocator);
    if (!mapped) return;
    auto* dst = mapped->Data();
    allocator.ClearRetiringForSlot(frame.frames.currentJointSlot, FrameResources::kJointBufferRingSize,
                                   [dst](uint32_t offset, uint32_t count) noexcept {
                                       for (uint32_t i = 0; i < count; ++i) dst[offset + i] = Mat4x4::Identity();
                                   });
}

} // namespace ZHLN::Renderer
