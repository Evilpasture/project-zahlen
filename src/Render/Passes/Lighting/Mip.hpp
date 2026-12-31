// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include "Render/TargetManager.hpp"
#include "Vulkan/Graph/RenderPassDecl.hpp"

namespace ZHLN::Renderer::Passes {

// Generates the linear mip pyramid on `Res_LightingGI` right after `RTGIComposite`
// and `Emissive` finish writing mip 0, enabling deterministic Tier 2 cone-traced
// mip selection (`0.20 <= roughness <= 0.40`) in `Reflection` with zero temporal noise.
struct LightingMip: Vk::RenderPass<"LightingMip", Vk::TransferDstWriteThenShaderRead<Res_LightingGI>> {
    const TargetManager::GraphResources& graphResources;

    void operator()(VkCommandBuffer cmd) const noexcept {
        const auto& dst = graphResources.lightingGI;
        dst.GenerateMipmaps(cmd);
    }
};

} // namespace ZHLN::Renderer::Passes
