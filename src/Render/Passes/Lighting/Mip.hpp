// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include "Render/Frame.hpp"
#include "Vulkan/Graph/RenderPassDecl.hpp"

namespace ZHLN::Renderer::Passes {

// Generates the linear mip pyramid on `Res_LightingGI` right after `RTGIComposite`
// and `Emissive` finish writing mip 0, enabling deterministic Tier 2 cone-traced
// mip selection (`0.20 <= roughness <= 0.40`) in `Reflection` with zero temporal noise.
struct LightingMip: Vk::RenderPass<"LightingMip", Vk::TransferDstWriteThenShaderRead<Res_LightingGI>> {
    Frame& frame;

    void operator()(VkCommandBuffer cmd) const noexcept {
        const auto& dst = frame.graphResources.lightingGI;
        if (dst.mipLevels > 1) {
            Vk::GenerateMipmaps(cmd, dst.image.Handle(), dst.extent.width, dst.extent.height);
        } else {
            dst.View().Mip(0).Transition<VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL>(cmd);
        }
    }
};

} // namespace ZHLN::Renderer::Passes
