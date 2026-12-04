// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "render/RenderTargetTags.hpp"
#include "vulkan/graph/RenderPassDecl.hpp"

namespace ZHLN::Renderer {
struct CsgResources;
struct CullingResources;
struct MeshParticlePipelines;
struct RenderFrame;
} // namespace ZHLN::Renderer

namespace ZHLN::Renderer::Passes {

struct GBufferResolvePass:
    Vk::RenderPass<
        "MainPass2",
        Vk::ColorWrite<Res_SceneColor>,
        Vk::ColorWrite<Res_Velocity>,
        Vk::ColorWrite<Res_NormRough>,
        Vk::ColorWrite<Res_BakedMask>,
        Vk::DepthStencilWrite<Res_Depth>,
        Vk::ComputeRead<Res_HiZ>> {
    CullingResources&            cull;
    const CsgResources&          csg;
    const MeshParticlePipelines& particles;
    RenderFrame&                 frame;

    void operator()(Vk::RasterPassContextBase& pass) const noexcept;
};

} // namespace ZHLN::Renderer::Passes
