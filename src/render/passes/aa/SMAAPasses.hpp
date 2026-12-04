// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "render/RenderTargetTags.hpp"
#include "vulkan/graph/RenderPassDecl.hpp"

namespace ZHLN::Renderer {
struct AntiAliasingResources;
struct RenderFrame;
} // namespace ZHLN::Renderer

namespace ZHLN::Renderer::Passes {

// Depth and normal/roughness are read by the hybrid edge detector so that
// silhouettes and hard creases survive even where HDR luma is locally flat.
struct SmaaEdgePass:
    Vk::RenderPass<"SmaaEdge", Vk::ShaderRead<Res_HdrSceneColor>, Vk::ShaderRead<Res_Depth>, Vk::ShaderRead<Res_NormRough>,
                   Vk::ColorWrite<Res_SmaaEdge>> {
    AntiAliasingResources& aa;
    RenderFrame&           frame;

    void operator()(Vk::RasterPassContextBase& ctx) const noexcept;
};

struct SmaaWeightPass: Vk::RenderPass<"SmaaWeight", Vk::ShaderRead<Res_SmaaEdge>, Vk::ColorWrite<Res_SmaaWeight>> {
    AntiAliasingResources& aa;
    RenderFrame&           frame;

    void operator()(Vk::RasterPassContextBase& ctx) const noexcept;
};

struct SmaaBlendPass: Vk::RenderPass<"SmaaBlend", Vk::ShaderRead<Res_HdrSceneColor>, Vk::ShaderRead<Res_SmaaWeight>, Vk::ColorWrite<Res_AccumCurrent>> {
    AntiAliasingResources& aa;
    RenderFrame&           frame;

    void operator()(Vk::RasterPassContextBase& ctx) const noexcept;
};

} // namespace ZHLN::Renderer::Passes
