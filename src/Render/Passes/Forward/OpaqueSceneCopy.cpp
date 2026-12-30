// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/Passes/Forward/OpaqueSceneCopy.hpp"
#include "Render/Frame.hpp"

namespace ZHLN::Renderer::Passes {

void OpaqueSceneCopy::operator()(VkCommandBuffer cmd) const noexcept {
    const auto& src = graphResources.hdrSceneColor;
    const auto& dst = graphResources.transLightingTarget;

    const VkExtent3D extent {src.Extent().width, src.Extent().height, 1};

    Vk::CopyImage(cmd, src.Image().Handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst.Image().Handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, extent);

    if (dst.MipLevels() > 1) {
        Vk::GenerateMipmaps(cmd, dst.Image().Handle(), dst.Extent().width, dst.Extent().height);
    } else {
        dst.View().Mip(0).Transition<VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL>(cmd);
    }
}

} // namespace ZHLN::Renderer::Passes
