// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "render/RenderInternal.hpp"
#include <core/ErrorCode.hpp>
#include <cstdint>
#include <utility>

namespace ZHLN::Renderer {

auto RenderContext::Impl::CreateRenderTexture(Extent2D extent, TextureFormat format) noexcept -> std::expected<TextureID, ErrorCode> {
    if (extent.width == 0 || extent.height == 0 || ctx.Device() == VK_NULL_HANDLE) {
        return std::unexpected(Vk::DescriptorHeapError::AllocationFailed);
    }

    VkFormat vkFormat = VK_FORMAT_UNDEFINED;
    switch (format) {
        case TextureFormat::RGBA8_UNorm: vkFormat = VK_FORMAT_R8G8B8A8_UNORM; break;
        case TextureFormat::RGBA16F:     vkFormat = VK_FORMAT_R16G16B16A16_SFLOAT; break;
        default:                         return std::unexpected(TextureDataError::UnsupportedFormat);
    }
    const uint32_t       width       = extent.width;
    const uint32_t       height      = extent.height;
    const Vk::ImageUsage usage       = Vk::ImageUsage::ColorAttachment | Vk::ImageUsage::Sampled | Vk::ImageUsage::TransferSrc;

    const auto imageConfig = Vk::ImageConfig::Texture2D({width, height}, vkFormat, usage);
    auto imageRes = Vk::Image::Create(allocator, imageConfig);
    if (!imageRes) {
        return std::unexpected(imageRes.error());
    }
    auto image = std::move(*imageRes);
    defer _([&] { allocator.DestroyImage(image); });
    const VkImage imageID = image.Handle();

    auto viewRes = image.CreateAttachmentView(ctx.Device());
    if (!viewRes) {
        return std::unexpected(viewRes.error());
    }
    auto attachmentView = std::move(*viewRes);

    const Vk::ImageView descriptorView = image.View();
    auto texture = textureManager.AdoptTexture(std::move(image), descriptorView, width, height);
    if (!texture) {
        return std::unexpected(texture.error());
    }

    auto& entry = renderTextures.emplace(*texture, RenderTexture {}).first->second;
    entry.attachmentView = std::move(attachmentView);
    entry.image = Vk::ImageSlice {imageID, entry.attachmentView, VkExtent2D {width, height}, vkFormat};
    return *texture;
}

void RenderContext::Impl::DestroyRenderTexture(TextureID handle) noexcept {
    const auto it = renderTextures.find(handle);
    if (it == renderTextures.end()) {
        return;
    }

    deletionQueue.EnqueueAttachmentView(ctx.Device(), std::move(it->second.attachmentView));
    renderTextures.erase(it);
    textureManager.Unload(handle);
}

}
