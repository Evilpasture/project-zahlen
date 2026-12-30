// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"
#include "Render/TargetTags.hpp"
#include "Vulkan/Graph/RenderPassDecl.hpp"

namespace ZHLN::Renderer {
class DrawQueueManager;
} // namespace ZHLN::Renderer

namespace ZHLN::Renderer::Passes {

struct TranslucentPre:
    Vk::RenderPass<
        "TransPrePass",
        Vk::ColorWrite<Res_TransNorm>,
        Vk::ColorWrite<Res_TransAnisotropy>,
        Vk::ColorWrite<Res_TransSheen>,
        Vk::DepthStencilWrite<Res_TransDepth>> {
    const DrawQueueManager& queues;
    const VkViewport&       viewport;
    bool                    meshShading;

    void operator()(Vk::RasterPassContextBase& pass) const noexcept;
};

} // namespace ZHLN::Renderer::Passes
