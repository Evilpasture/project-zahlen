// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "Render/PassPayloads.hpp"
#include "Render/TargetTags.hpp"
#include "Vulkan/Graph/RenderPassDecl.hpp"

namespace ZHLN::Renderer {
struct PostProcessResources;
struct Frame;
} // namespace ZHLN::Renderer

namespace ZHLN::Renderer::Passes {

struct ClusteredLighting:
    Vk::RenderPass<
        "Lighting",
        Vk::FragmentAndComputeRead<Res_SceneColor>,
        Vk::FragmentAndComputeRead<Res_NormRough>,
        Vk::FragmentAndComputeRead<Res_BakedMask>,
        Vk::FragmentAndComputeRead<Res_Depth>,
        // The sun's mask, resolved by SunShadowMask (which is what reads
        // Res_ShadowMap now). Cascade PCSS and the contact ray do not run here;
        // this pass fetches their answer.
        Vk::FragmentAndComputeRead<Res_SunShadowMask>,
        Vk::ShaderRead<Res_ShadowAtlas>,
        Vk::ShaderRead<Res_Ao>,
        Vk::ColorWrite<Res_Lighting>,
        Vk::ColorWrite<Res_LightingAo>> {
    const PostProcessResources&   post;
    Frame&                  frame;
    Slang::ScenePassPushConstants pc {};

    void operator()(Vk::RasterPassContextBase& ctx) const noexcept;
};

} // namespace ZHLN::Renderer::Passes
