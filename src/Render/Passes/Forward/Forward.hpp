// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "Render/PassPayloads.hpp"
#include "Render/TargetTags.hpp"
#include "Vulkan/Graph/RenderPassDecl.hpp"

namespace ZHLN::Renderer {
struct ForwardResources;
struct Frame;
} // namespace ZHLN::Renderer

namespace ZHLN::Renderer::Passes {

// Draws opaque forward-only materials (clearcoat, anisotropy, sheen, specular,
// opaque unlit) directly into Res_HdrSceneColor with depth writes BEFORE
// OpaqueSceneCopy so glass refractions and reflections capture them.
struct ForwardOpaque: Vk::RenderPass<"ForwardOpaque", Vk::ColorWrite<Res_HdrSceneColor>, Vk::DepthStencilWrite<Res_Depth>, Vk::ShaderRead<Res_TransLighting>> {
    using PushConstants = ObjectConstants;

    const ForwardResources& forward;
    Frame&                  frame;

    void operator()(Vk::RasterPassContextBase& ctx) const noexcept;
};

// Clears the per-pixel A-buffer linked-list heads (0xFFFFFFFF) and atomic node counter (0).
struct ForwardOITClear: Vk::RenderPass<"ForwardOITClear"> {
    const ForwardResources& forward;
    Frame&                  frame;

    void operator()(VkCommandBuffer cmd) const noexcept;
};

// Depth-only raster pass that shades overlapping transparent / transmissive /
// additive fragments and appends packed nodes to the per-pixel linked list.
struct ForwardTransparentCapture:
    Vk::RenderPass<"ForwardTransparentCapture", Vk::DepthStencilWrite<Res_Depth>, Vk::ShaderRead<Res_TransLighting>> {
    using PushConstants = ObjectConstants;

    const ForwardResources& forward;
    Frame&                  frame;

    void operator()(Vk::RasterPassContextBase& ctx) const noexcept;
};

// Dual-path compute resolve over the A-buffer:
//   * Raster: exact back-to-front compositing + depth-checked mipmapped refraction.
//   * RT: BVH reflection (with screen-cache hit reuse) + multi-bounce Snell refraction,
//     TIR, thin-walled vs Beer-Lambert absorption, and RT sun + atlas punctual shadows.
struct ForwardResolve:
    Vk::RenderPass<
        "ForwardResolve",
        Vk::ComputeRead<Res_RcgiProbes>,
        Vk::ComputeRead<Res_RcgiCascadeA>,
        Vk::ComputeRead<Res_ShadowAtlas>,
        Vk::ComputeRead<Res_Depth>,
        Vk::ComputeRead<Res_TransLighting>,
        Vk::ComputeWrite<Res_HdrSceneColor>> {
    const ForwardResources& forward;
    Frame&                  frame;

    void operator()(VkCommandBuffer cmd) const noexcept;
};

// Draws particles, debug lines, and (only when A-buffer OIT is unavailable)
// blended transparent geometry directly into Res_HdrSceneColor.
struct Forward: Vk::RenderPass<"Forward", Vk::ColorWrite<Res_HdrSceneColor>, Vk::DepthStencilWrite<Res_Depth>, Vk::ShaderRead<Res_TransLighting>> {
    using PushConstants = ObjectConstants;

    const ForwardResources& forward;
    Frame&                  frame;

    void operator()(Vk::RasterPassContextBase& ctx) const noexcept;
};

} // namespace ZHLN::Renderer::Passes
