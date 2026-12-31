// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "Render/TargetTags.hpp"
#include "Vulkan/Graph/RenderPassDecl.hpp"
#include <Zahlen/Math/Matrix.hpp>

namespace ZHLN::Renderer {
struct DecalResources;
class DrawQueueManager;
} // namespace ZHLN::Renderer

namespace ZHLN::Renderer::Passes {

// A decal repaints albedo and normal/roughness over a surface it does not own,
// so it deliberately leaves Res_BakedMask alone: the pixels underneath keep the
// ambient ownership the G-buffer pass gave them, which is what a decal on a
// lightmapped wall should inherit. Its pipeline is also a two-attachment pass of
// its own (BuildDecalPipeline), not a variant of the compact G-buffer.
struct Decal: Vk::RenderPass<"DecalPass", Vk::ShaderRead<Res_Depth>, Vk::ColorWrite<Res_SceneColor>, Vk::ColorWrite<Res_NormRough>> {
    const DecalResources& decals;
    const DrawQueueManager& queues;
    const Mat4x4&           unjitteredViewProj;

    void operator()(Vk::RasterPassContextBase& ctx) const noexcept;
};

} // namespace ZHLN::Renderer::Passes
