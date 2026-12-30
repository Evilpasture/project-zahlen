// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"
#include "Render/PassPayloads.hpp"
#include "Render/TargetTags.hpp"
#include "Vulkan/Graph/RenderPassDecl.hpp"

namespace ZHLN::Renderer {
struct ForwardResources;
class DrawQueueManager;
} // namespace ZHLN::Renderer

namespace ZHLN::Renderer::Passes {

// Compact deferred materials cannot store an emissive attachment. Their
// material emission is sampled a second time and additively rasterized into
// HDR LightingGI after GI composition, before reflection reads that target.
struct Emissive:
    Vk::RenderPass<"Emissive", Vk::ColorWriteRGB<Res_LightingGI>, Vk::DepthStencilWrite<Res_Depth>> {
    using PushConstants = ObjectConstants;

    const ForwardResources& forward;
    const DrawQueueManager& queues;
    const VkViewport&       viewport;
    bool                    meshShading;

    void operator()(Vk::RasterPassContextBase& pass) const noexcept;
};

} // namespace ZHLN::Renderer::Passes
