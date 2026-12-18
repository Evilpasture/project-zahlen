// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include "Render/TargetTags.hpp"
#include "Vulkan/Graph/RenderPassDecl.hpp"

namespace ZHLN::Renderer {
struct CullingResources;
struct Frame;
} // namespace ZHLN::Renderer

namespace ZHLN::Renderer::Passes {

struct HiZGenerate: Vk::RenderPass<"HiZGenerate", Vk::ShaderRead<Res_Depth>, Vk::ComputeWrite<Res_HiZ>> {
    CullingResources&   cull;
    Frame&        frame;

    void operator()(VkCommandBuffer cmd) const noexcept;
};

// Keep the culling pyramid intact; AO needs the depth after opaque resolve
// and viewmodel rendering, not the earlier occluder-only snapshot.
struct AODepthGenerate: Vk::RenderPass<"AoDepthGenerate", Vk::FragmentAndComputeRead<Res_Depth>, Vk::ComputeWrite<Res_AoDepth>> {
    CullingResources& cull;
    Frame&      frame;

    void operator()(VkCommandBuffer cmd) const noexcept;
};

} // namespace ZHLN::Renderer::Passes
