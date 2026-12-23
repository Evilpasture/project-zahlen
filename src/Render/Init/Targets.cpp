// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/Internal.hpp"
#include <Core/Error.hpp>
#include <GeneratedGpuTypes.hpp>
#include <algorithm>

namespace ZHLN::Renderer {

void ApplyImageDebugNames(Context::Impl& impl) noexcept {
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

std::expected<void, ErrorCode> Context::Impl::RecreateTargets(VkExtent2D ext) {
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

    if (auto immediate = Vk::ExecuteImmediate(graphicsCmdRing, [&](VkCommandBuffer cmd) {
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

    if (auto oit_res = EnsureForwardOITBuffers(targetExt); !oit_res) {
        return oit_res;
    }

    ApplyImageDebugNames(*this);
    return {};
}

std::expected<void, ErrorCode> Context::Impl::EnsureForwardOITBuffers(VkExtent2D ext) {
    if (!forward.oitSupported || ext.width == 0 || ext.height == 0) {
        return {};
    }
    if (forward.transWidth == ext.width && forward.transHeight == ext.height && forward.transHeadBuffer.Valid() &&
        forward.transNodeBuffer.Valid() && forward.transCounterBuffer.Valid()) {
        return {};
    }

    const uint64_t pixelCount = static_cast<uint64_t>(ext.width) * static_cast<uint64_t>(ext.height);
    const uint32_t maxNodes   = static_cast<uint32_t>(std::min<uint64_t>(pixelCount * 4ull, 4ull * 1024ull * 1024ull));
    const VkDeviceSize nodeBytes = static_cast<VkDeviceSize>(maxNodes) * sizeof(Slang::TransparentNode);

    auto headRes = Vk::TypedBuffer<uint32_t>::Create(
        allocator, static_cast<size_t>(pixelCount),
        Vk::BufferUsage::Storage | Vk::BufferUsage::TransferDst | Vk::BufferUsage::ShaderDeviceAddress,
        Vk::MemoryUsage::GPUOnly
    );
    if (!headRes) {
        return std::unexpected(headRes.error());
    }

    auto nodeRes = Vk::Buffer::Create(
        allocator, nodeBytes,
        Vk::BufferUsage::Storage | Vk::BufferUsage::ShaderDeviceAddress,
        Vk::MemoryUsage::GPUOnly
    );
    if (!nodeRes) {
        allocator.DestroyBuffer(*headRes);
        return std::unexpected(nodeRes.error());
    }

    auto counterRes = Vk::TypedBuffer<uint32_t>::Create(
        allocator, 1u,
        Vk::BufferUsage::Storage | Vk::BufferUsage::TransferDst | Vk::BufferUsage::ShaderDeviceAddress,
        Vk::MemoryUsage::GPUOnly
    );
    if (!counterRes) {
        allocator.DestroyBuffer(*nodeRes);
        allocator.DestroyBuffer(*headRes);
        return std::unexpected(counterRes.error());
    }

    forward.DestroyOITBuffers(allocator);
    forward.transHeadBuffer    = std::move(*headRes);
    forward.transNodeBuffer    = std::move(*nodeRes);
    forward.transCounterBuffer = std::move(*counterRes);
    forward.transWidth         = ext.width;
    forward.transHeight        = ext.height;
    forward.transMaxNodes      = maxNodes;

    Vk::Debug::SetBufferName(ctx, forward.transHeadBuffer.Handle(), "ForwardOIT.Heads");
    Vk::Debug::SetBufferName(ctx, forward.transNodeBuffer.Handle(), "ForwardOIT.Nodes");
    Vk::Debug::SetBufferName(ctx, forward.transCounterBuffer.Handle(), "ForwardOIT.Counter");
    return {};
}

} // namespace ZHLN::Renderer
