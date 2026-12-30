// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/Passes/Forward/OpaqueSceneCopy.hpp"
#include "Render/Frame.hpp"

namespace ZHLN::Renderer::Passes {

void OpaqueSceneCopy::operator()(VkCommandBuffer cmd) const noexcept {
    const auto& src = graphResources.hdrSceneColor;
    const auto& dst = graphResources.transLightingTarget;

    const VkExtent3D extent {src.Extent().width, src.Extent().height, 1};

    Vk::CopyImage(cmd, src.Handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst.Handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, extent);

    dst.GenerateMipmaps(cmd);
}

} // namespace ZHLN::Renderer::Passes
