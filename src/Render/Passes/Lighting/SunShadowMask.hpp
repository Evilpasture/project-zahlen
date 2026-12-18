// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Render/PassPayloads.hpp"
#include "Render/TargetTags.hpp"
#include "Vulkan/Graph/RenderPassDecl.hpp"

namespace ZHLN::Renderer {
struct Frame;
} // namespace ZHLN::Renderer

namespace ZHLN::Renderer::Passes {

// Cascade PCSS and the hardware sun contact ray, once per pixel, followed by a
// two-pass separable 5-tap edge-stopping bilateral filter (horizontal into
// Res_SunShadowMaskScratch, vertical back into Res_SunShadowMask, both
// R16_SFLOAT). The lighting pass multiplies the filtered mask in, so its
// fragment stage never runs the blocker search, the Vogel-disk fan-out, the
// divergent BVH walk or the denoiser -- see sun_shadow_mask.slang and
// sun_shadow_denoise.slang.
//
// Usages: both Res_SunShadowMask and Res_SunShadowMaskScratch are ComputeWrite
// so they stay in GENERAL across PCSS -> H -> V with internal compute barriers;
// the graph then transitions Res_SunShadowMask to SHADER_READ_ONLY_OPTIMAL
// before ClusteredLighting reads it.
struct SunShadowMask:
    Vk::RenderPass<
        "SunShadowMask",
        Vk::FragmentAndComputeRead<Res_Depth>,
        Vk::FragmentAndComputeRead<Res_NormRough>,
        Vk::ShaderRead<Res_ShadowMap>,
        Vk::ComputeWrite<Res_SunShadowMask>,
        Vk::ComputeWrite<Res_SunShadowMaskScratch>> {
    Frame& frame;

    void operator()(VkCommandBuffer cmd) const noexcept;
};

} // namespace ZHLN::Renderer::Passes
