// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"
#include "Render/PassPayloads.hpp"
#include "Render/TargetTags.hpp"
#include "Vulkan/Graph/RenderPassDecl.hpp"

namespace ZHLN::Renderer {
class DrawQueueManager;
} // namespace ZHLN::Renderer

namespace ZHLN::Renderer::Passes {

// Source draws its 3D skybox as a second world behind the main one, and keeps
// it behind the map with a depth-range remap: the world's clip depth occupies
// [0, kSkyDepthSplit] and the background layer is compressed into
// [kSkyDepthSplit, 1] (BandedClipDepth in common.slang), so no background
// fragment can ever win a depth test against world geometry -- "the map wins
// every pixel it covers" is enforced by the rasterizer, wherever the skybox
// model sits. This pass runs after GBufferBase and draws the background
// layer into the same G-buffer and the same depth target: the band gives its
// pieces self-occlusion and the ordinary clustered shading path, and the depth
// test confines them to the pixels the world left empty. Pixels no layer drew
// keep the cleared depth and are shaded from the environment.
struct BackgroundGBuffer:
    Vk::RenderPass<
        "SkyboxGBuffer",
        Vk::ColorWrite<Res_SceneColor>,
        Vk::ColorWrite<Res_Velocity>,
        Vk::ColorWrite<Res_NormRough>,
        Vk::ColorWrite<Res_BakedMask>,
        Vk::DepthStencilWrite<Res_Depth>> {
    using PushConstants = ObjectConstants;

    const DrawQueueManager& queues;
    const VkViewport&       viewport;
    bool                    meshShading;

    void operator()(Vk::RasterPassContextBase& pass) const noexcept;
};

} // namespace ZHLN::Renderer::Passes
