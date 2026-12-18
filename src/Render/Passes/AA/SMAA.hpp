// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "Render/TargetTags.hpp"
#include "Vulkan/Graph/RenderPassDecl.hpp"

namespace ZHLN::Renderer {
struct AntiAliasingResources;
struct Frame;
} // namespace ZHLN::Renderer

namespace ZHLN::Renderer::Passes {

// Depth and normal/roughness are read by the hybrid edge detector so that
// silhouettes and hard creases survive even where HDR luma is locally flat.
struct SMAAEdge:
    Vk::RenderPass<"SmaaEdge", Vk::ShaderRead<Res_HdrSceneColor>, Vk::ShaderRead<Res_Depth>, Vk::ShaderRead<Res_NormRough>,
                   Vk::ColorWrite<Res_SmaaEdge>> {
    AntiAliasingResources& aa;
    Frame&           frame;

    void operator()(Vk::RasterPassContextBase& ctx) const noexcept;
};

struct SMAAWeight: Vk::RenderPass<"SmaaWeight", Vk::ShaderRead<Res_SmaaEdge>, Vk::ColorWrite<Res_SmaaWeight>> {
    AntiAliasingResources& aa;
    Frame&           frame;

    void operator()(Vk::RasterPassContextBase& ctx) const noexcept;
};

struct SMAABlend: Vk::RenderPass<"SmaaBlend", Vk::ShaderRead<Res_HdrSceneColor>, Vk::ShaderRead<Res_SmaaWeight>, Vk::ColorWrite<Res_AccumCurrent>> {
    AntiAliasingResources& aa;
    Frame&           frame;

    void operator()(Vk::RasterPassContextBase& ctx) const noexcept;
};

} // namespace ZHLN::Renderer::Passes
