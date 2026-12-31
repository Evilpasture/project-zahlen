// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Core/RenderCore.hpp"
#include <algorithm>
#include <bit>

namespace ZHLN::Vk {

inline ScopedScissor::ScopedScissor(const VkCommandBuffer cmd, const ScissorDesc& desc) noexcept: commandRect(cmd), resetScissor(desc.fallback) {
    vkCmdSetScissor(commandRect, 0, 1, &desc.target);
}

inline ScopedScissor::~ScopedScissor() noexcept {
    vkCmdSetScissor(commandRect, 0, 1, &resetScissor);
}

inline void CopyImageToBuffer(
    const VkCommandBuffer    cmd,
    const VkImage            srcImage,
    const VkBuffer           dstBuffer,
    const VkExtent2D         extent,
    const VkImageLayout      layout,
    const VkImageAspectFlags aspect
) noexcept {
    const VkBufferImageCopy2 region {
        .sType             = VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2,
        .bufferRowLength   = extent.width,
        .bufferImageHeight = extent.height,
        .imageSubresource =
            {
                .aspectMask     = aspect,
                .mipLevel       = 0,
                .baseArrayLayer = 0,
                .layerCount     = 1,
            },
        .imageExtent = {extent.width, extent.height, 1},
    };
    const VkCopyImageToBufferInfo2 info {
        .sType          = VK_STRUCTURE_TYPE_COPY_IMAGE_TO_BUFFER_INFO_2,
        .srcImage       = srcImage,
        .srcImageLayout = layout,
        .dstBuffer      = dstBuffer,
        .regionCount    = 1,
        .pRegions       = &region,
    };
    vkCmdCopyImageToBuffer2(cmd, &info);
}

inline void CopyImage(
    const VkCommandBuffer cmd,
    const VkImage         srcImage,
    const VkImageLayout   srcLayout,
    const VkImage         dstImage,
    const VkImageLayout   dstLayout,
    const VkExtent3D      extent
) noexcept {
    const VkImageCopy2 region {
        .sType = VK_STRUCTURE_TYPE_IMAGE_COPY_2,
        .srcSubresource =
            {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .layerCount = 1,
            },
        .dstSubresource =
            {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .layerCount = 1,
            },
        .extent = extent,
    };
    const VkCopyImageInfo2 info {
        .sType          = VK_STRUCTURE_TYPE_COPY_IMAGE_INFO_2,
        .srcImage       = srcImage,
        .srcImageLayout = srcLayout,
        .dstImage       = dstImage,
        .dstImageLayout = dstLayout,
        .regionCount    = 1,
        .pRegions       = &region,
    };
    vkCmdCopyImage2(cmd, &info);
}

inline void CopyImageToBuffer(
    const VkCommandBuffer cmd, const ImageSlice src, const BufferSlice dst, const VkImageLayout layout
) noexcept {
    const VkBufferImageCopy2 region {
        .sType             = VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2,
        .bufferOffset      = dst.offset,
        .bufferRowLength   = src.extent.width,
        .bufferImageHeight = src.extent.height,
        .imageSubresource  =
            {
                .aspectMask     = src.aspect,
                .mipLevel       = src.baseMip,
                .baseArrayLayer = src.baseLayer,
                .layerCount     = src.layerCount,
            },
        .imageExtent = src.extent,
    };
    const VkCopyImageToBufferInfo2 info {
        .sType          = VK_STRUCTURE_TYPE_COPY_IMAGE_TO_BUFFER_INFO_2,
        .srcImage       = src.image,
        .srcImageLayout = layout,
        .dstBuffer      = dst.buffer,
        .regionCount    = 1,
        .pRegions       = &region,
    };
    vkCmdCopyImageToBuffer2(cmd, &info);
}

inline void CopyImage(
    const VkCommandBuffer cmd, const ImageSlice src, const VkImageLayout srcLayout, const ImageSlice dst, const VkImageLayout dstLayout
) noexcept {
    const VkImageCopy2 region {
        .sType = VK_STRUCTURE_TYPE_IMAGE_COPY_2,
        .srcSubresource =
            {
                .aspectMask     = src.aspect,
                .mipLevel       = src.baseMip,
                .baseArrayLayer = src.baseLayer,
                .layerCount     = src.layerCount,
            },
        .dstSubresource =
            {
                .aspectMask     = dst.aspect,
                .mipLevel       = dst.baseMip,
                .baseArrayLayer = dst.baseLayer,
                .layerCount     = dst.layerCount,
            },
        .extent = src.extent,
    };
    const VkCopyImageInfo2 info {
        .sType          = VK_STRUCTURE_TYPE_COPY_IMAGE_INFO_2,
        .srcImage       = src.image,
        .srcImageLayout = srcLayout,
        .dstImage       = dst.image,
        .dstImageLayout = dstLayout,
        .regionCount    = 1,
        .pRegions       = &region,
    };
    vkCmdCopyImage2(cmd, &info);
}

inline void ExecuteCommands(const VkCommandBuffer primary, const std::span<const VkCommandBuffer> secondaries) noexcept {
    if (!secondaries.empty()) {
        vkCmdExecuteCommands(primary, static_cast<uint32_t>(secondaries.size()), secondaries.data());
    }
}

constexpr auto GetMipLevels(const uint32_t width, const uint32_t height) noexcept -> uint32_t {
    return std::bit_width(std::max(width, height));
}

template <uint32_t Width, uint32_t Height>
consteval auto GetMipLevels() noexcept -> uint32_t {
    return GetMipLevels(Width, Height);
}

inline void GenerateMipmaps(
    const VkCommandBuffer       cmd,
    const VkImage               image,
    const uint32_t              width,
    const uint32_t              height,
    const VkPipelineStageFlags2 shaderReadStage
) noexcept {
    GenerateMipmaps(cmd, image, width, height, GetMipLevels(width, height), shaderReadStage);
}

inline void GenerateMipmaps(
    const VkCommandBuffer       cmd,
    const VkImage               image,
    const uint32_t              width,
    const uint32_t              height,
    const uint32_t              mipLevels,
    const VkPipelineStageFlags2 shaderReadStage
) noexcept {
    if (cmd == VK_NULL_HANDLE || image == VK_NULL_HANDLE || width == 0 || height == 0 || mipLevels == 0) {
        return;
    }

    uint32_t mipWidth  = width;
    uint32_t mipHeight = height;
    for (uint32_t mip = 1; mip < mipLevels; ++mip) {
        const VkImageSubresourceRange srcMipRange {
            .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel   = mip - 1,
            .levelCount     = 1,
            .baseArrayLayer = 0,
            .layerCount     = 1,
        };
        ImageBarrier::Transition(
            image,
            srcMipRange,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_PIPELINE_STAGE_2_TRANSFER_BIT,
            VK_ACCESS_2_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_2_TRANSFER_BIT,
            VK_ACCESS_2_TRANSFER_READ_BIT
        )
            .Record(cmd);

        const int32_t     nextWidth  = static_cast<int32_t>(std::max(mipWidth / 2, 1U));
        const int32_t     nextHeight = static_cast<int32_t>(std::max(mipHeight / 2, 1U));
        const VkImageBlit blit {
            .srcSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .mipLevel = mip - 1, .layerCount = 1},
            .srcOffsets     = {{0, 0, 0}, {static_cast<int32_t>(mipWidth), static_cast<int32_t>(mipHeight), 1}},
            .dstSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .mipLevel = mip, .layerCount = 1},
            .dstOffsets     = {{0, 0, 0}, {nextWidth, nextHeight, 1}},
        };
        vkCmdBlitImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);

        ImageBarrier::Transition(
            image,
            srcMipRange,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_2_TRANSFER_BIT,
            VK_ACCESS_2_TRANSFER_READ_BIT,
            shaderReadStage,
            VK_ACCESS_2_SHADER_READ_BIT
        )
            .Record(cmd);

        mipWidth  = std::max(mipWidth / 2, 1U);
        mipHeight = std::max(mipHeight / 2, 1U);
    }

    const VkImageSubresourceRange lastMipRange {
        .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
        .baseMipLevel   = mipLevels - 1,
        .levelCount     = 1,
        .baseArrayLayer = 0,
        .layerCount     = 1,
    };
    ImageBarrier::Transition(
        image,
        lastMipRange,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        VK_PIPELINE_STAGE_2_TRANSFER_BIT,
        VK_ACCESS_2_TRANSFER_WRITE_BIT,
        shaderReadStage,
        VK_ACCESS_2_SHADER_READ_BIT
    )
        .Record(cmd);
}

} // namespace ZHLN::Vk
