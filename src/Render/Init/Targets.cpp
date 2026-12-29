// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Presentation/Target.hpp"
#include "Render/FeatureBank.hpp"
#include "Render/FrameExecution.hpp"
#include "Render/PresentationState.hpp"
#include "Render/ResourceStore.hpp"
#include "Render/SceneBindings.hpp"
#include <Core/Error.hpp>
#include <GeneratedGpuTypes.hpp>
#include <algorithm>

namespace ZHLN::Renderer {

void FrameExecution::ApplyImageDebugNames(const SceneBindings& bindingsRef, ResourceStore& resourcesRef, const PresentationState& presentationRef) const noexcept {
    const auto& ctx = device.ctx;

    targets.NameGraphTargets();

    auto* history = accumulationHistory.begin();
    Vk::Debug::SetImageName(ctx, history[0].image.Handle(), "AccumHistory0");
    Vk::Debug::SetImageName(ctx, history[1].image.Handle(), "AccumHistory1");
    Vk::Debug::SetImageName(ctx, presentationRef.primaryDepthTarget.image.Handle(), "DepthTarget");
    Vk::Debug::SetImageName(ctx, targets.ShadowMapPrev().image.Handle(), "ShadowMapPrev");
    Vk::Debug::SetImageName(ctx, bindingsRef.iblPayload.brdfLutImage.Handle(), "IBL.BrdfLut");
    Vk::Debug::SetImageName(ctx, bindingsRef.iblPayload.prefilteredImage.Handle(), "IBL.PrefilteredCube");
    Vk::Debug::SetImageName(ctx, bindingsRef.ltcMatImage.Handle(), "LTC.Mat");
    Vk::Debug::SetImageName(ctx, bindingsRef.ltcAmpImage.Handle(), "LTC.Amp");

    resourcesRef.textureManager.NameSlots();

    const auto& swapchain = presentationRef.presenter.swapchain.Get();
    for (uint32_t i = 0; i < swapchain.imageCount; ++i) {
        Vk::Debug::SetImageName(ctx, swapchain.images[i], std::format("Swapchain{}", i));
    }
}

std::expected<void, ErrorCode> FrameExecution::RecreateTargets(FeatureBank& features, VkExtent2D ext) {
    if (!presentation.presenter.Rebuild(ext.width, ext.height)) {
        return std::unexpected(Vk::PresentationError::SwapchainCreationFailed);
    }

    const VkExtent2D targetExt = presentation.presenter.Extent();
    if (presentation.presentationTarget.IsTTY() && targetExt.width > 0 && targetExt.height > 0) {
        presentation.presentationTarget.SetFramebufferExtent(targetExt.width, targetExt.height);
    }

    auto depthTarget = Vk::RenderTarget<Vk::Format::D32_SFloat_S8_UInt>::Create(
        device.allocator, device.ctx.Device(), targetExt, {.usage = Vk::ImageUsage::DepthStencilAttachment | Vk::ImageUsage::Sampled}
    );
    if (!depthTarget) {
        return std::unexpected(depthTarget.error());
    }
    presentation.primaryDepthTarget.Destroy(device.allocator);
    presentation.primaryDepthTarget = std::move(*depthTarget);

    const VkExtent3D voxelExt = features.fog.VoxelDispatchExtent();
    if (voxelExt.width == 0 || voxelExt.height == 0 || voxelExt.depth == 0) {
        return std::unexpected(Vk::PipelineBuilderError::PipelineCreationFailed);
    }

    auto assign = [&](auto& member, auto e) -> std::expected<void, ErrorCode> {
        if (!e) {
            return std::unexpected(e.error());
        }
        member.Destroy(device.allocator);
        member = std::move(*e);
        return {};
    };

    for (auto& history: accumulationHistory) {
        auto result = assign(history, Vk::RenderTarget<Res_AccumCurrent>::Create(
            device.allocator, device.ctx.Device(), targetExt, {.usage = Vk::ImageUsage::ColorAttachment | Vk::ImageUsage::Sampled | Vk::ImageUsage::TransferDst}
        ));
        if (!result) {
            return result;
        }
    }

    if (auto targets_res = targets.Recreate(targetExt, voxelExt); !targets_res) {
        return targets_res;
    }

    if (auto immediate = Vk::ExecuteImmediate(device.graphicsCmdRing, [&](VkCommandBuffer cmd) {
        targets.RecordInitialLayouts(cmd);

        Vk::ClearColorAndTransition(cmd, Color4 {}, accumulationHistory.Current(), accumulationHistory.Previous());

        if (bindings.decalDepthSlot.Valid()) {
            bindings.heapManager.BindImage(bindings.decalDepthSlot, presentation.primaryDepthTarget.image.View(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }

        presentation.primaryDepthTarget.DiscardTo<VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL>(cmd);
        presentation.primaryDepthTarget.Transition<VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL>(cmd);
    }); !immediate) [[unlikely]] {
        return std::unexpected(immediate.error());
    }

    bindings.WriteTransLightingToHeap(targets);

    if (auto oit_res = features.EnsureForwardOITBuffers(targetExt); !oit_res) {
        return oit_res;
    }

    ApplyImageDebugNames(bindings, resources, presentation);
    return {};
}

std::expected<void, ErrorCode> FeatureBank::EnsureForwardOITBuffers(VkExtent2D ext) {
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
        device.allocator, static_cast<size_t>(pixelCount),
        Vk::BufferUsage::Storage | Vk::BufferUsage::TransferDst | Vk::BufferUsage::ShaderDeviceAddress,
        Vk::MemoryUsage::GPUOnly
    );
    if (!headRes) {
        return std::unexpected(headRes.error());
    }

    auto nodeRes = Vk::Buffer::Create(
        device.allocator, nodeBytes,
        Vk::BufferUsage::Storage | Vk::BufferUsage::ShaderDeviceAddress,
        Vk::MemoryUsage::GPUOnly
    );
    if (!nodeRes) {
        device.allocator.DestroyBuffer(*headRes);
        return std::unexpected(nodeRes.error());
    }

    auto counterRes = Vk::TypedBuffer<uint32_t>::Create(
        device.allocator, 1u,
        Vk::BufferUsage::Storage | Vk::BufferUsage::TransferDst | Vk::BufferUsage::ShaderDeviceAddress,
        Vk::MemoryUsage::GPUOnly
    );
    if (!counterRes) {
        device.allocator.DestroyBuffer(*nodeRes);
        device.allocator.DestroyBuffer(*headRes);
        return std::unexpected(counterRes.error());
    }

    forward.DestroyOITBuffers(device.allocator);
    forward.transHeadBuffer    = std::move(*headRes);
    forward.transNodeBuffer    = std::move(*nodeRes);
    forward.transCounterBuffer = std::move(*counterRes);
    forward.transWidth         = ext.width;
    forward.transHeight        = ext.height;
    forward.transMaxNodes      = maxNodes;

    Vk::Debug::SetBufferName(device.ctx, forward.transHeadBuffer.Handle(), "ForwardOIT.Heads");
    Vk::Debug::SetBufferName(device.ctx, forward.transNodeBuffer.Handle(), "ForwardOIT.Nodes");
    Vk::Debug::SetBufferName(device.ctx, forward.transCounterBuffer.Handle(), "ForwardOIT.Counter");
    return {};
}

} // namespace ZHLN::Renderer
