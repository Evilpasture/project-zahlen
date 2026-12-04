// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "vulkan/VulkanHeader.hpp"

#include "render/RenderTargetTags.hpp"
#include "vulkan/graph/RenderPassDecl.hpp"

namespace ZHLN::Renderer {
struct RenderFrame;
} // namespace ZHLN::Renderer

namespace ZHLN::Renderer::Passes {

struct RtgiCompositePass:
    Vk::RenderPass<
        "RtgiComposite",
        Vk::ComputeRead<Res_SceneColor>,
        Vk::ComputeRead<Res_Depth>,
        Vk::ComputeRead<Res_NormRough>,
        Vk::ComputeRead<Res_Lighting>,
        Vk::ComputeRead<Res_LightingAo>,
        Vk::ComputeRead<Res_RcgiProbes>,
        Vk::ComputeRead<Res_RcgiCascadeA>,
        Vk::ComputeWrite<Res_LightingGI>> {
    RenderFrame& frame;

    void operator()(VkCommandBuffer cmd) const noexcept;
};

} // namespace ZHLN::Renderer::Passes
