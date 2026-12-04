// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "render/pipelines/ComputeSimPipeline.hpp"
#include "render/passes/ComputePass.hpp"
#include "render/passes/culling/ClusterCullingPass.hpp"
#include "render/passes/simulation/MeshParticleUpdatePass.hpp"
#include "render/passes/simulation/ParticleUpdatePass.hpp"
#include "render/passes/volumetric/VolumetricPasses.hpp"
#include "vulkan/graph/RenderGraph.hpp"
#include <ShaderBindings.hpp>
#include "render/DeviceLoss.hpp" // IsDeviceLost; Impl comes from ComputeSimPipeline.hpp
#include <Zahlen/Log.hpp>
#include <render/RenderOutcome.hpp>

namespace ZHLN::Renderer::Pipelines {

namespace {

void RebuildClusterBounds(RenderContext::Impl& impl, VkCommandBuffer cmd, uint32_t fIdx) noexcept {
    if (!impl.frameState.clusterBoundsDirty || !impl.culling.clusterBoundsPass.Valid() || !impl.culling.clusterBoundsPass.HasFixedDispatchDomain()) {
        return;
    }

    const Vk::HeapBlockBase block = impl.heapManager.WriteHeapParameters<Shaders::ClusterBounds>(
        impl.culling.clusterBoundsHeapBindings, Vk::Slot<"out_Bounds">(impl.clusterBoundsBuffer), Vk::Slot<"frame">(impl.frames.frameUniformBuffers[fIdx])
    );
    impl.culling.clusterBoundsPass.DispatchHeapIndexed(cmd, block);
    impl.clusterBoundsBuffer.SyncForComputeRead(cmd);
    impl.frameState.clusterBoundsDirty = false;
}

template <typename Resources, typename Tag, typename Binder, typename RefFn>
void BindExternalReflected(Binder& binder, RefFn&& makeRef) {
    if constexpr (Vk::IsInList<Resources, Tag>::value) {
        auto ref = std::forward<RefFn>(makeRef)();
        binder.template Bind<Tag>(ref);
    }
}

void RecordComputeFrame(RenderContext::Impl& impl, VkCommandBuffer cmd, float dt) noexcept {
    const uint32_t fIdx = impl.presenter.frameIndex;
    RebuildClusterBounds(impl, cmd, fIdx);

    // The async compute stream records its own frame, over the same slot: same
    // per-frame storage, its own recording.
    RenderFrame frame {impl, fIdx};

    auto computeGraph =
        Vk::MakePassPack(
            Passes::ClusterCullingPass {.cull = impl.culling, .frame = frame}, Passes::ComputePass<Passes::VolumetricFogInjectDesc> {.frame = frame},
            Passes::ComputePass<Passes::VolumetricLightInjectDesc> {.frame = frame}, Passes::ComputePass<Passes::VolumetricIntegrationDesc> {.frame = frame},
            Passes::ParticleUpdatePass {.particles = impl.particleUpdate, .frame = frame, .dt = dt},
            Passes::MeshParticleUpdatePass {.particles = impl.particleUpdate, .frame = frame, .dt = dt}
        )
            .BuildGraph();

    using ComputeResources = typename decltype(computeGraph)::Resources;
    typename decltype(computeGraph)::Binder compBinder;

    compBinder.AutoBind(impl);

    BindExternalReflected<ComputeResources, Res_ShadowMap>(compBinder, [&] { return Vk::MakeRef<Res_ShadowMap>(impl.targets.ShadowMapPrev()); });

    auto* diagnostics = impl.diagnostics.gpuDiagnostics.IsActive() ? &impl.diagnostics.gpuDiagnostics : nullptr;
    computeGraph.Execute(cmd, compBinder, impl.presenter.frameIndex, &impl.diagnostics.gpuProfiler, diagnostics);
}

} // namespace

auto ComputeSimPipeline::Submit(RenderContext::Impl& impl, float dt) noexcept -> RenderResult {
    if (impl.ctx.Device() == VK_NULL_HANDLE) {
        return {};
    }

    const uint32_t slot = impl.presenter.frameIndex;

    impl.currentDt = dt;
    // The async compute buffer is its own command stream, so it begins with its
    // own heap state: nothing on the graphics stream carries over to it, and
    // nothing on it carries back.
    auto recording = impl.BeginStream(impl.computePools[slot][0]);
    if (!recording) {
        return std::unexpected(recording.error());
    }
    RecordComputeFrame(impl, recording->Handle(), dt);
    auto executable = std::move(*recording).End();
    if (!executable) {
        return std::unexpected(executable.error());
    }

    std::array<Vk::SemaphoreSubmit, 2> waits {};
    uint32_t                           waitCount = 0;
    const uint32_t                     prevSlot  = Vk::PreviousFrameSlot(slot);
    if (auto prevGfxDep = impl.presenter.sync.GetGraphicsWaitDependency(prevSlot, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT)) {
        waits[waitCount++] = *prevGfxDep;
    }
    if (auto prevCompDep = impl.presenter.sync.GetComputeWaitDependency(prevSlot, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT)) {
        waits[waitCount++] = *prevCompDep;
    }

    auto compSync  = impl.presenter.sync.PrepareComputeSubmit(slot);
    auto submitted = Vk::QueueSubmit(impl.ctx.ComputeQueue(), std::move(*executable), std::span<const Vk::SemaphoreSubmit> {waits.data(), waitCount}, compSync.Signal());

    if (!submitted) [[unlikely]] {
        // One channel per branch: recovery owns the loss line, and this site owns
        // everything else -- including its own name and code, which is what the
        // blanket loss line cannot carry.
        if (!IsDeviceLost(submitted.error())) {
            kLog.Warn("Compute submission failed ({}).", submitted.error());
        }
        return std::unexpected(AsFrameError(submitted.error()));
    }

    impl.presenter.sync.OnComputeSubmitted(slot, compSync.timelineValue);
    impl.frameState.computeSubmitted = true;
    return {};
}

} // namespace ZHLN::Renderer::Pipelines
