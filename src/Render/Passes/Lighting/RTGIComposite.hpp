// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include "Render/TargetTags.hpp"
#include "Vulkan/Graph/RenderPassDecl.hpp"

namespace ZHLN::Renderer {
struct Frame;
} // namespace ZHLN::Renderer

namespace ZHLN::Renderer::Passes {

struct RTGIComposite:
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
    Frame& frame;

    void operator()(VkCommandBuffer cmd) const noexcept;
};

} // namespace ZHLN::Renderer::Passes
