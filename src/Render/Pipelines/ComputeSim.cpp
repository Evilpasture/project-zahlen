// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/Pipelines/ComputeSim.hpp"
#include "Render/Passes/Compute.hpp"
#include "Render/Passes/Culling/Cluster.hpp"
#include "Render/Passes/Simulation/MeshParticleUpdate.hpp"
#include "Render/Passes/Simulation/ParticleUpdate.hpp"
#include "Render/Passes/Volumetric/Volumetric.hpp"
#include "Vulkan/Graph/RenderGraph.hpp"
#include <ShaderBindings.hpp>
#include "Render/DeviceLoss.hpp" // IsDeviceLost; Impl comes from ComputeSim.hpp
#include <Core/EngineLog.hpp>
#include <Render/Outcome.hpp>

namespace ZHLN::Renderer::Pipelines {

namespace {

using ClusterBoundsPushConstants = Slang::ClusterBoundsPushConstants;
static_assert(GPUABI::ScenePassPayload<ClusterBoundsPushConstants>, "a pass payload that outgrew the push blob's prefix, asserted where it is declared");

bool RebuildClusterBounds(Context::Impl& impl, VkCommandBuffer cmd) noexcept {
    if (!impl.frameState.clusterBoundsDirty || !impl.clusterBoundsValid || !impl.culling.clusterBoundsPass.Valid() ||
        !impl.culling.clusterBoundsPass.HasFixedDispatchDomain()) {
        return false;
    }

    const Vk::HeapBlockBase block = impl.heapManager.WriteHeapParameters<Shaders::ClusterBounds>(
        impl.culling.clusterBoundsHeapBindings, Vk::Slot<"out_Bounds">(impl.clusterBoundsBuffer)
    );
    impl.culling.clusterBoundsPass.DispatchHeapIndexed<Shaders::Modules::ClusterBoundsCS>(cmd, block, impl.clusterBoundsPush);
    impl.clusterBoundsBuffer.SyncForComputeRead(cmd);
    return true;
}

template <typename Resources, typename Tag, typename Binder, typename RefFn>
void BindExternalReflected(Binder& binder, RefFn&& makeRef) {
    if constexpr (Vk::IsInList<Resources, Tag>::value) {
        auto ref = std::forward<RefFn>(makeRef)();
        binder.template Bind<Tag>(ref);
    }
}

bool RecordComputeFrame(Context::Impl& impl, VkCommandBuffer cmd, float dt) noexcept {
    const uint32_t fIdx                 = impl.presenter.frameIndex;
    const bool     rebuiltClusterBounds = RebuildClusterBounds(impl, cmd);

    // The async compute stream records its own frame, over the same slot: same
    // per-frame storage, its own recording.
    Frame frame {impl, fIdx};

    auto computeGraph =
        Vk::MakePassPack(
            Passes::ClusterCulling {.cull = impl.culling, .frame = frame}, Passes::Compute<Passes::VolumetricFogInjectDesc> {.frame = frame},
            Passes::Compute<Passes::VolumetricLightInjectDesc> {.frame = frame}, Passes::Compute<Passes::VolumetricIntegrationDesc> {.frame = frame},
            Passes::ParticleUpdate {.particles = impl.particleUpdate, .frame = frame, .dt = dt},
            Passes::MeshParticleUpdate {.particles = impl.particleUpdate, .frame = frame, .dt = dt}
        )
            .BuildGraph();

    using ComputeResources = typename decltype(computeGraph)::Resources;
    typename decltype(computeGraph)::Binder compBinder;

    compBinder.AutoBind(impl);

    BindExternalReflected<ComputeResources, Res_ShadowMap>(compBinder, [&] { return Vk::MakeRef<Res_ShadowMap>(impl.targets.ShadowMapPrev()); });

    auto* diagnostics = impl.diagnostics.gpuDiagnostics.IsActive() ? &impl.diagnostics.gpuDiagnostics : nullptr;
    computeGraph.Execute(cmd, compBinder, impl.presenter.frameIndex, &impl.diagnostics.gpuProfiler, diagnostics);
    return rebuiltClusterBounds;
}

} // namespace

auto ComputeSim::Submit(Context::Impl& impl, float dt) noexcept -> RenderResult {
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
    const bool rebuiltClusterBounds = RecordComputeFrame(impl, recording->Handle(), dt);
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
    auto submitted = impl.ctx.ComputeQueue().Submit(std::move(*executable), std::span<const Vk::SemaphoreSubmit> {waits.data(), waitCount}, compSync.Signal());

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
        impl.frameState.clusterBoundsDirty = false;
    }
    impl.presenter.sync.OnComputeSubmitted(slot, compSync.timelineValue);
    impl.frameState.computeSubmitted = true;
    return {};
}

} // namespace ZHLN::Renderer::Pipelines
