// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "vulkan/VulkanHeader.hpp"

#include "vulkan/Rendering.hpp"
#include "vulkan/graph/RenderPassDecl.hpp"

namespace ZHLN::Renderer {
struct CullingResources;
struct RenderFrame;
} // namespace ZHLN::Renderer

namespace ZHLN::Renderer::Passes {

struct ClusterCullingPass: Vk::RenderPass<"ClusterCulling"> {
    CullingResources&   cull;
    RenderFrame&        frame;

    void operator()(VkCommandBuffer cmd) const noexcept;
};

} // namespace ZHLN::Renderer::Passes
