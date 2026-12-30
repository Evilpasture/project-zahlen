// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include "Render/GPULayout.hpp"
#include "Vulkan/Memory/BufferSpan.hpp"

#include "Vulkan/Rendering.hpp"
#include "Vulkan/Graph/RenderPassDecl.hpp"

namespace ZHLN::Vk {
template <typename T>
class TypedBuffer;
} // namespace ZHLN::Vk

namespace ZHLN::Renderer {
struct CullingResources;
class SceneBindings;
} // namespace ZHLN::Renderer

namespace ZHLN::Renderer::Passes {

struct ClusterCulling: Vk::RenderPass<"ClusterCulling"> {
    CullingResources&   cull;
    SceneBindings&      bindings;
    const Vk::TypedBuffer<ClusterBounds>& clusterBoundsBuffer;
    Vk::BufferSpan<ClusterVolume>         clusterGridBuffers;
    Vk::BufferSpan<uint32_t>              lightIndexListBuffers;
    Vk::BufferSpan<uint32_t>              globalCounterBuffers;
    Vk::BufferSpan<FrameUniforms>         frameUniformBuffers;
    Vk::BufferSpan<Light>                 lightStorageBuffers;

    void operator()(VkCommandBuffer cmd) const noexcept;
};

} // namespace ZHLN::Renderer::Passes
