// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/Passes/Forward/OpaqueSceneCopy.hpp"
#include "Render/Frame.hpp"

namespace ZHLN::Renderer::Passes {

void OpaqueSceneCopy::operator()(VkCommandBuffer cmd) const noexcept {
    const auto& src = graphResources.hdrSceneColor;
    const auto& dst = graphResources.transLightingTarget;

    Vk::CopyImage(cmd, src.AsSlice(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst.AsSlice(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

    dst.GenerateMipmaps(cmd);
}

} // namespace ZHLN::Renderer::Passes
