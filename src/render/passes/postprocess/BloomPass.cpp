// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "render/passes/postprocess/BloomPass.hpp"
#include "render/PassPayloads.hpp"
#include "render/RenderFrame.hpp"
#include "render/Renderer.hpp"
#include <ShaderBindings.hpp>
#include <algorithm>

namespace ZHLN::Renderer::Passes {

void BloomPass::operator()(VkCommandBuffer cmd) const noexcept {
    using namespace Shaders;

    const auto srcHdr     = Vk::Assume<Vk::ComputeRead<Res_HdrSceneColor>>(frame.graphResources.hdrSceneColor);
    const auto thresh     = Vk::AssumeLayout<VK_IMAGE_LAYOUT_GENERAL>(frame.graphResources.bloomThresholdTarget);
    const auto down1      = Vk::AssumeLayout<VK_IMAGE_LAYOUT_GENERAL>(frame.graphResources.bloomDown1);
    const auto down2      = Vk::AssumeLayout<VK_IMAGE_LAYOUT_GENERAL>(frame.graphResources.bloomDown2);
    const auto down3      = Vk::AssumeLayout<VK_IMAGE_LAYOUT_GENERAL>(frame.graphResources.bloomDown3);
    const auto up2        = Vk::AssumeLayout<VK_IMAGE_LAYOUT_GENERAL>(frame.graphResources.bloomUp2);
    const auto up1        = Vk::AssumeLayout<VK_IMAGE_LAYOUT_GENERAL>(frame.graphResources.bloomUp1);
    const auto bloomFinal = Vk::AssumeLayout<VK_IMAGE_LAYOUT_GENERAL>(frame.graphResources.bloomFinalTarget);

    Vk::ComputeChain thresholdChain(frame.renderer.heapManager, cmd);
    Vk::ComputeChain downChain(frame.renderer.heapManager, cmd);
    Vk::ComputeChain upChain(frame.renderer.heapManager, cmd);

    const auto Kawase = [](int mode, const auto& src) noexcept {
        return KawasePushConstants {
            .mode          = mode,
            .rcpWidth      = 1.0f / static_cast<float>(src.Extent().width),
            .rcpHeight     = 1.0f / static_cast<float>(src.Extent().height),
            .glowIntensity = 0.0f
        };
    };

    ThresholdPushConstants thresholdPush {
        .mode          = 0,
        .rcpWidth      = 1.0f / static_cast<float>(srcHdr.Extent().width),
        .rcpHeight     = 1.0f / static_cast<float>(srcHdr.Extent().height),
        .glowIntensity = std::max(frame.settings.post.glowIntensity, 0.0f),
        .exposure      = std::max(frame.settings.post.exposure, 1e-4f)
    };

    thresholdChain.Step<BloomThreshold>(
        frame.renderer.post.bloomThreshold, thresh.Extent(), thresholdPush, Vk::Slot<"texInput">(srcHdr), Vk::Slot<"outImage">(thresh)
    );

    Vk::MemoryBarrier::ComputeWriteToRead().Record(cmd);

    downChain.Step<BloomDown>(frame.renderer.post.bloomDown, down1.Extent(), Kawase(0, thresh), Vk::Slot<"texInput">(thresh), Vk::Slot<"outImage">(down1));
    downChain.Step<BloomDown>(frame.renderer.post.bloomDown, down2.Extent(), Kawase(0, down1), Vk::Slot<"texInput">(down1), Vk::Slot<"outImage">(down2));
    downChain.Step<BloomDown>(frame.renderer.post.bloomDown, down3.Extent(), Kawase(0, down2), Vk::Slot<"texInput">(down2), Vk::Slot<"outImage">(down3));

    Vk::MemoryBarrier::ComputeWriteToRead().Record(cmd);

    upChain.Step<BloomUp>(
        frame.renderer.post.bloomUp, up2.Extent(), Kawase(1, down3), Vk::Slot<"texInput">(down3), Vk::Slot<"texLow">(down2), Vk::Slot<"outImage">(up2)
    );
    upChain.Step<BloomUp>(
        frame.renderer.post.bloomUp, up1.Extent(), Kawase(1, up2), Vk::Slot<"texInput">(up2), Vk::Slot<"texLow">(down1), Vk::Slot<"outImage">(up1)
    );
    upChain.Step<BloomUp>(
        frame.renderer.post.bloomUp, bloomFinal.Extent(), Kawase(1, up1), Vk::Slot<"texInput">(up1), Vk::Slot<"texLow">(thresh),
        Vk::Slot<"outImage">(bloomFinal)
    );
}

} // namespace ZHLN::Renderer::Passes
