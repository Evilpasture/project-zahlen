// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/Passes/Culling/Cluster.hpp"
#include "Render/Frame.hpp"
#include "Render/Renderer.hpp"
#include "Render/Passes/Culling/Resources.hpp"
#include <ShaderBindings.hpp>

namespace ZHLN::Renderer::Passes {

void ClusterCulling::operator()(VkCommandBuffer cmd) const noexcept {
    const auto& counterBuffer = globalCounterBuffers;

    Vk::FillBuffer(cmd, counterBuffer);
    counterBuffer.SyncForComputeReadWrite(cmd);

    const auto block = bindings.HeapManagerRef().WriteHeapParameters<Shaders::ClusterCulling>(
        cull.clusterCullingHeapBindings, Vk::Slot<"in_Bounds">(clusterBoundsBuffer), Vk::Slot<"out_Grid">(clusterGridBuffers),
        Vk::Slot<"out_IndexList">(lightIndexListBuffers), Vk::Slot<"out_Counter">(globalCounterBuffers),
        Vk::Slot<"frame">(frameUniformBuffers), Vk::Slot<"lights">(lightStorageBuffers)
    );

    cull.clusterCullingPass.DispatchHeapIndexed(cmd, block);
}

} // namespace ZHLN::Renderer::Passes
