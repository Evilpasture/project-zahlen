// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/Passes/GBuffer/Culling.hpp"
#include "Render/Constants.hpp"
#include "Render/Frame.hpp"
#include "Render/PassPayloads.hpp"
#include "Render/Renderer.hpp"
#include "Render/Passes/Culling/Resources.hpp"
#include <ShaderBindings.hpp>
#include <algorithm>

namespace ZHLN::Renderer::Passes {

bool UsesGpuCulling(const CullingResources& cull, const bool indirectValid, const bool meshShading, const uint32_t drawCount) noexcept {
    return cull.cullingPass.pipeline.Valid() && indirectValid && drawCount != 0 && drawCount <= kGpuCullingMaxInstances && !Diag::DisableGpuCulling() && !meshShading;
}

void GBufferCulling::operator()(VkCommandBuffer cmd) const noexcept {
    const auto drawCount = static_cast<uint32_t>(frame.execution.queues.Draws().size());
    if (!UsesGpuCulling(cull, frame.indirectCommandsBuffers.Valid(), frame.meshShading, drawCount)) {
        return;
    }

    auto& countBuf = frame.secondPassCountBuffers;
    countBuf.SyncComputeForTransferWrite(cmd);
    Vk::FillBuffer(cmd, countBuf);
    countBuf.SyncForComputeReadWrite(cmd);

    const auto     sceneVp = frame.viewport;
    const uint32_t hizMips = std::min(frame.graphResources.hizMap.MipLevels(), kMaxGeneratedHiZMips);

    const CullingConstants pc {
        .viewProj       = frame.unjitteredViewProj,
        .hizScreenSize  = {sceneVp.width, sceneVp.height},
        .maxHiZMipLevel = hizMips > 0 ? hizMips - 1 : 0,
        .drawCount      = drawCount,
        .passIndex      = 0,
    };

    const auto block = frame.bindings.HeapManagerRef().WriteHeapParameters<Shaders::Culling>(
        cull.cullingHeapBindings, Vk::Slot<"g_instances">(frame.instanceDataBuffers), Vk::Slot<"g_indirectCommands">(frame.indirectCommandsBuffers),
        Vk::Slot<"g_hizTexture">(Vk::Assume<Vk::ComputeRead<Res_HiZ>>(frame.graphResources.hizMap)),
        Vk::Slot<"g_secondPassCandidates">(frame.secondPassCandidatesBuffers), Vk::Slot<"g_secondPassCount">(countBuf)
    );
    cull.cullingPass.DispatchHeapIndexedThreads<Shaders::Modules::CullingCS>(cmd, block, drawCount, 1, 1, pc);

    frame.indirectCommandsBuffers.SyncForIndirectRead(cmd);
    frame.secondPassCandidatesBuffers.SyncForComputeRead(cmd);
    countBuf.SyncForComputeRead(cmd);
}

void GBufferResolveCulling::operator()(VkCommandBuffer cmd) const noexcept {
    const auto drawCount = static_cast<uint32_t>(frame.execution.queues.Draws().size());
    if (!UsesGpuCulling(cull, frame.indirectCommandsBuffersPass2.Valid(), frame.meshShading, drawCount)) {
        return;
    }

    auto&                  indirectBuf = frame.indirectCommandsBuffersPass2;
    const auto             sceneVp     = frame.viewport;
    const auto             hizMips     = std::min(frame.graphResources.hizMap.MipLevels(), kMaxGeneratedHiZMips);
    const CullingConstants pc {
        .viewProj       = frame.unjitteredViewProj,
        .hizScreenSize  = {sceneVp.width, sceneVp.height},
        .maxHiZMipLevel = hizMips > 0 ? hizMips - 1 : 0,
        .drawCount      = drawCount,
        .passIndex      = 1,
    };

    indirectBuf.SyncIndirectForTransferWrite(cmd);
    Vk::FillBuffer(cmd, indirectBuf);
    indirectBuf.SyncForComputeReadWrite(cmd);

    const auto block = frame.bindings.HeapManagerRef().WriteHeapParameters<Shaders::Culling>(
        cull.cullingHeapBindings, Vk::Slot<"g_instances">(frame.instanceDataBuffers), Vk::Slot<"g_indirectCommands">(indirectBuf),
        Vk::Slot<"g_hizTexture">(Vk::Assume<Vk::ComputeRead<Res_HiZ>>(frame.graphResources.hizMap)),
        Vk::Slot<"g_secondPassCandidates">(frame.secondPassCandidatesBuffers), Vk::Slot<"g_secondPassCount">(frame.secondPassCountBuffers)
    );
    cull.cullingPass.DispatchHeapIndexedThreads<Shaders::Modules::CullingCS>(cmd, block, drawCount, 1, 1, pc);

    indirectBuf.SyncForIndirectRead(cmd);
}

} // namespace ZHLN::Renderer::Passes
