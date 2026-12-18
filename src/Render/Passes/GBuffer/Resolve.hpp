// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "Render/TargetTags.hpp"
#include "Vulkan/Graph/RenderPassDecl.hpp"

namespace ZHLN::Renderer {
struct CsgResources;
struct CullingResources;
struct MeshParticlePipelines;
struct Frame;
} // namespace ZHLN::Renderer

namespace ZHLN::Renderer::Passes {

struct GBufferResolve:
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
    Frame&                 frame;

    void operator()(Vk::RasterPassContextBase& pass) const noexcept;
};

} // namespace ZHLN::Renderer::Passes
