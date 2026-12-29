// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/Pipelines/ComputeSim.hpp"
#include "Render/DeviceLoss.hpp"
#include "Render/FeatureBank.hpp"
#include "Render/Frame.hpp"
#include "Render/FrameExecution.hpp"
#include "Render/Passes/Compute.hpp"
#include "Render/Passes/Culling/Cluster.hpp"
#include "Render/Passes/Simulation/MeshParticleUpdate.hpp"
#include "Render/Passes/Simulation/ParticleUpdate.hpp"
#include "Render/Passes/Volumetric/Volumetric.hpp"
#include "Vulkan/Graph/RenderGraph.hpp"
#include <Core/EngineLog.hpp>
#include <Render/Outcome.hpp>
#include <ShaderBindings.hpp>

namespace ZHLN::Renderer::Pipelines {

namespace {

using ClusterBoundsPushConstants = Slang::ClusterBoundsPushConstants;
static_assert(GPUABI::ScenePassPayload<ClusterBoundsPushConstants>, "a pass payload that outgrew the push blob's prefix, asserted where it is declared");

bool RebuildClusterBounds(FeatureBank& features, SceneBindings& bindings, FrameExecution& execution, VkCommandBuffer cmd) noexcept {
    if (!execution.frameState.clusterBoundsDirty || !features.clusterBoundsValid || !features.culling.clusterBoundsPass.Valid() ||
        !features.culling.clusterBoundsPass.HasFixedDispatchDomain()) {
        return false;
    }

    const Vk::HeapBlockBase block = bindings.heapManager.WriteHeapParameters<Shaders::ClusterBounds>(
        features.culling.clusterBoundsHeapBindings, Vk::Slot<"out_Bounds">(features.clusterBoundsBuffer)
    );
    features.culling.clusterBoundsPass.DispatchHeapIndexed<Shaders::Modules::ClusterBoundsCS>(cmd, block, features.clusterBoundsPush);
    features.clusterBoundsBuffer.SyncForComputeRead(cmd);
    return true;
}

template <typename Resources, typename Tag, typename Binder, typename RefFn>
void BindExternalReflected(Binder& binder, RefFn&& makeRef) {
    if constexpr (Vk::IsInList<Resources, Tag>::value) {
        auto ref = std::forward<RefFn>(makeRef)();
        binder.template Bind<Tag>(ref);
    }
}

bool RecordComputeFrame(FrameExecution& execution, FeatureBank& features, VkCommandBuffer cmd, float dt) noexcept {
    const uint32_t fIdx                 = execution.presentation.presenter.frameIndex;
    const bool     rebuiltClusterBounds = RebuildClusterBounds(features, execution.bindings, execution, cmd);

    // The async compute stream records its own frame, over the same slot: same
    // per-frame storage, its own recording.
    Frame frame {execution.device, execution.bindings, execution.resources, execution.presentation, execution, features, fIdx};

    auto computeGraph =
        Vk::MakePassPack(
            Passes::ClusterCulling {.cull = features.culling, .frame = frame}, Passes::Compute<Passes::VolumetricFogInjectDesc> {.frame = frame},
            Passes::Compute<Passes::VolumetricLightInjectDesc> {.frame = frame}, Passes::Compute<Passes::VolumetricIntegrationDesc> {.frame = frame},
            Passes::ParticleUpdate {.particles = features.particleUpdate, .frame = frame, .dt = dt},
            Passes::MeshParticleUpdate {.particles = features.particleUpdate, .frame = frame, .dt = dt}
        )
            .BuildGraph();

    using ComputeResources = typename decltype(computeGraph)::Resources;
    typename decltype(computeGraph)::Binder compBinder;

    compBinder.AutoBind(frame);

    BindExternalReflected<ComputeResources, Res_ShadowMap>(compBinder, [&] { return Vk::MakeRef<Res_ShadowMap>(execution.targets.ShadowMapPrev()); });

    auto* diagnostics = execution.device.diagnostics.gpuDiagnostics.IsActive() ? &execution.device.diagnostics.gpuDiagnostics : nullptr;
    computeGraph.Execute(cmd, compBinder, execution.presentation.presenter.frameIndex, &execution.device.diagnostics.gpuProfiler, diagnostics);
    return rebuiltClusterBounds;
}

} // namespace

auto ComputeSim::Submit(FrameExecution& execution, FeatureBank& features, float dt) noexcept -> RenderResult {
    if (execution.device.ctx.Device() == VK_NULL_HANDLE) {
        return {};
    }

    const uint32_t slot = execution.presentation.presenter.frameIndex;

    execution.currentDt = dt;
    // The async compute buffer is its own command stream, so it begins with its
    // own heap state: nothing on the graphics stream carries over to it, and
    // nothing on it carries back.
    auto recording = execution.bindings.BeginStream(execution.computePools[slot][0], execution, execution.presentation, execution.resources);
    if (!recording) {
        return std::unexpected(recording.error());
    }
    const bool rebuiltClusterBounds = RecordComputeFrame(execution, features, recording->Handle(), dt);
    auto executable = std::move(*recording).End();
    if (!executable) {
        return std::unexpected(executable.error());
    }

    std::array<Vk::SemaphoreSubmit, 2> waits {};
    uint32_t                           waitCount = 0;
    const uint32_t                     prevSlot  = Vk::PreviousFrameSlot(slot);
    if (auto prevGfxDep = execution.presentation.presenter.sync.GetGraphicsWaitDependency(prevSlot, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT)) {
        waits[waitCount++] = *prevGfxDep;
    }
    if (auto prevCompDep = execution.presentation.presenter.sync.GetComputeWaitDependency(prevSlot, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT)) {
        waits[waitCount++] = *prevCompDep;
    }

    auto compSync  = execution.presentation.presenter.sync.PrepareComputeSubmit(slot);
    auto submitted = execution.device.ctx.ComputeQueue().Submit(std::move(*executable), std::span<const Vk::SemaphoreSubmit> {waits.data(), waitCount}, compSync.Signal());

    if (!submitted) [[unlikely]] {
        // One channel per branch: recovery owns the loss line, and this site owns
        // everything else -- including its own name and code, which is what the
        // blanket loss line cannot carry.
        if (!IsDeviceLost(submitted.error())) {
            kLog.Warn("Compute submission failed ({}).", ErrorCode(submitted.error()));
        }
        return std::unexpected(AsFrameError(submitted.error()));
    }

    if (rebuiltClusterBounds) {
        execution.frameState.clusterBoundsDirty = false;
    }
    execution.presentation.presenter.sync.OnComputeSubmitted(slot, compSync.timelineValue);
    execution.frameState.computeSubmitted = true;
    return {};
}

} // namespace ZHLN::Renderer::Pipelines
