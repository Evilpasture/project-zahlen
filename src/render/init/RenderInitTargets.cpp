// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "render/RenderInternal.hpp"
#include <core/Error.hpp>

namespace ZHLN::Renderer {

void ApplyImageDebugNames(RenderContext::Impl& impl) noexcept {
    const auto& ctx = impl.ctx;

    impl.targets.NameGraphTargets();

    auto* history = impl.accumulationHistory.begin();
    Vk::Debug::SetImageName(ctx, history[0].image.Handle(), "AccumHistory0");
    Vk::Debug::SetImageName(ctx, history[1].image.Handle(), "AccumHistory1");
    Vk::Debug::SetImageName(ctx, impl.primaryDepthTarget.image.Handle(), "DepthTarget");
    Vk::Debug::SetImageName(ctx, impl.targets.ShadowMapPrev().image.Handle(), "ShadowMapPrev");
    Vk::Debug::SetImageName(ctx, impl.iblPayload.brdfLutImage.Handle(), "IBL.BrdfLut");
    Vk::Debug::SetImageName(ctx, impl.iblPayload.prefilteredImage.Handle(), "IBL.PrefilteredCube");
    Vk::Debug::SetImageName(ctx, impl.ltcMatImage.Handle(), "LTC.Mat");
    Vk::Debug::SetImageName(ctx, impl.ltcAmpImage.Handle(), "LTC.Amp");

    impl.textureManager.NameSlots();

    const auto& swapchain = impl.presenter.swapchain.Get();
    for (uint32_t i = 0; i < swapchain.imageCount; ++i) {
        Vk::Debug::SetImageName(ctx, swapchain.images[i], std::format("Swapchain{}", i));
    }
}

std::expected<void, ErrorCode> RenderContext::Impl::RecreateTargets(VkExtent2D ext) {
    if (!presenter.Rebuild(ext.width, ext.height)) {
        return std::unexpected(Vk::PresentationError::SwapchainCreationFailed);
    }

    const VkExtent2D targetExt = presenter.Extent();
    if (presentationTarget.IsTTY() && targetExt.width > 0 && targetExt.height > 0) {
        presentationTarget.SetFramebufferExtent(targetExt.width, targetExt.height);
    }

    auto depthTarget = Vk::RenderTarget<Vk::Format::D32_SFloat_S8_UInt>::Create(
        allocator, ctx.Device(), targetExt, {.usage = Vk::ImageUsage::DepthStencilAttachment | Vk::ImageUsage::Sampled}
    );
    if (!depthTarget) {
        return std::unexpected(depthTarget.error());
    }
    primaryDepthTarget.Destroy(allocator);
    primaryDepthTarget = std::move(*depthTarget);

    const VkExtent3D voxelExt = fog.VoxelDispatchExtent();
    if (voxelExt.width == 0 || voxelExt.height == 0 || voxelExt.depth == 0) {
        return std::unexpected(Vk::PipelineBuilderError::PipelineCreationFailed);
    }

    auto assign = [&](auto& member, auto e) -> std::expected<void, ErrorCode> {
        if (!e) {
            return std::unexpected(e.error());
        }
        member.Destroy(allocator);
        member = std::move(*e);
        return {};
    };

    for (auto& history: accumulationHistory) {
        auto result = assign(history, Vk::RenderTarget<Res_AccumCurrent>::Create(
            allocator, ctx.Device(), targetExt, {.usage = Vk::ImageUsage::ColorAttachment | Vk::ImageUsage::Sampled | Vk::ImageUsage::TransferDst}
        ));
        if (!result) {
            return result;
        }
    }

    if (auto targets_res = targets.Recreate(targetExt, voxelExt); !targets_res) {
        return targets_res;
    }

    if (auto immediate = Vk::ExecuteImmediate(ctx, graphicsCmdRing, [&](VkCommandBuffer cmd) {
        targets.RecordInitialLayouts(cmd);

        Vk::ClearColorAndTransition(cmd, Color4 {}, accumulationHistory.Current(), accumulationHistory.Previous());

        if (decalDepthSlot.Valid()) {
            heapManager.BindImage(decalDepthSlot, primaryDepthTarget.image.View(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }

        primaryDepthTarget.DiscardTo<VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL>(cmd);
        primaryDepthTarget.Transition<VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL>(cmd);
    }); !immediate) [[unlikely]] {
        return std::unexpected(immediate.error());
    }

    WriteTransLightingToHeap();

    ApplyImageDebugNames(*this);
    return {};
}

} // namespace ZHLN::Renderer
