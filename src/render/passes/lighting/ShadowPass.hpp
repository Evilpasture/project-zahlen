// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "vulkan/VulkanHeader.hpp"

#include "render/RenderTargetTags.hpp"
#include "vulkan/graph/RenderPassDecl.hpp"

namespace ZHLN::Renderer {
struct MeshParticlePipelines;
struct RenderFrame;
} // namespace ZHLN::Renderer

namespace ZHLN::Renderer::Passes {

struct ShadowPass: Vk::RenderPass<"MainShadow", Vk::DepthWrite<Res_ShadowMap>, Vk::DepthWrite<Res_ShadowAtlas>> {
    const MeshParticlePipelines& particles;
    RenderFrame&                 frame;

    void operator()(VkCommandBuffer cmd) const noexcept;
};

} // namespace ZHLN::Renderer::Passes
