// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include <Zahlen/Core/Defer.hpp>
#include <Core/ErrorCode.hpp>
#include <cstddef>
#include <string_view>
#include <span>
#include "Vulkan/Core/Context.hpp"
#include "Vulkan/Memory/Allocator.hpp"
#include "Vulkan/Execution/Commands.hpp"
#include "Vulkan/Memory/TextureResource.hpp"
#include "Vulkan/Core/RenderCore.hpp"
#include "Vulkan/Memory/StagingContext.hpp"
#include "Vulkan/Diagnostics/DebugNames.hpp"

namespace ZHLN::Vk {

struct Upload2DDesc {
    const void*      data;
    uint32_t         width;
    uint32_t         height;
    VkFormat         format;
    size_t           texelBytes = 4;
    bool             generateMips = true;
    std::string_view debugName    = {};
};

struct Upload3DDesc {
    const void*      data;
    uint32_t         width;
    uint32_t         height;
    uint32_t         depth;
    VkFormat         format;
    std::string_view debugName = {};
};

struct UploadCubeDesc {
    std::span<const void* const, 6> faceData;
    uint32_t                        size;
    VkFormat                        format;
    std::string_view                debugName = {};
};

class TextureUploader {
  public:
    TextureUploader(
        const Context&                        ctx,
        Allocator&                            allocator,
        StagingRingBuffer&                    staging,
        CommandRing<QueueTags::Graphics, 8>&  cmdRing
    ) noexcept
        : _device(ctx.Device()), _addressTracker(ctx.AddressTracker()), _graphicsQueue(ctx.GraphicsQueue()), _allocator(allocator), _staging(staging), _cmdRing(cmdRing) {}

    [[nodiscard]] auto Upload2D(const Upload2DDesc& desc) const noexcept -> std::expected<TextureResource, ErrorCode> {
        const size_t     byteSize = static_cast<size_t>(desc.width) * desc.height * desc.texelBytes;
        const uint32_t   mips     = desc.generateMips ? GetMipLevels(desc.width, desc.height) : 1;
        const ImageUsage usage    = ImageUsage::Sampled | ImageUsage::TransferDst | (desc.generateMips ? ImageUsage::TransferSrc : ImageUsage::None);

        const ImageConfig imageConfig = ImageConfig::Texture2D({desc.width, desc.height}, desc.format, usage, mips);
        auto imgRes = Image::Create(_allocator, imageConfig);
        if (!imgRes) return std::unexpected(imgRes.error());
        ZHLN::defer _([&] { _allocator.DestroyImage(*imgRes); });

        const ImageView view = imgRes->View(VK_IMAGE_ASPECT_COLOR_BIT, 0, mips);

        if (byteSize > _staging.Capacity()) {
            // Do not turn a legitimate large image into an out-of-bounds memcpy
            // merely because it exceeds the reusable ring. The dedicated path
            // owns its CPU-visible buffer until the synchronous copy completes.
            auto dedicated = StagingContext::Begin(_allocator, _device, _graphicsQueue);
            if (!dedicated) {
                return std::unexpected(dedicated.error());
            }
            if (auto copied = dedicated->UploadImage2D(imgRes->Handle(), desc.width, desc.height, mips, desc.data, byteSize); !copied) {
                return std::unexpected(copied.error());
            }
            auto submitted = std::move(*dedicated).ExecuteAsync();
            if (!submitted) {
                return std::unexpected(submitted.error());
            }
            submitted->Wait();
        } else {
            auto stagingAlloc = _staging.Allocate(byteSize);
            if (!stagingAlloc) {
                return std::unexpected(stagingAlloc.error());
            }
            std::memcpy(stagingAlloc->mappedData, desc.data, byteSize);

            if (auto uploaded = ExecuteImmediate(_cmdRing, _staging, [&](VkCommandBuffer cmd) {
                view.DiscardTo<VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL>(cmd);

                const VkBufferImageCopy2 region = {
                    .sType             = VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2,
                    .pNext             = nullptr,
                    .bufferOffset      = stagingAlloc->slice.offset,
                    .bufferRowLength   = 0,
                    .bufferImageHeight = 0,
                    .imageSubresource  = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .mipLevel = 0, .baseArrayLayer = 0, .layerCount = 1},
                    .imageOffset       = {0, 0, 0},
                    .imageExtent       = {desc.width, desc.height, 1},
                };
                CopyBufferToImage(cmd, stagingAlloc->slice.buffer, imgRes->Handle(), region);

                if (desc.generateMips && mips > 1) {
                    GenerateMipmaps(cmd, imgRes->Handle(), desc.width, desc.height);
                } else {
                    view.Mip(0).Transition<VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL>(cmd);
                }
            }); !uploaded) [[unlikely]] {
                return std::unexpected(uploaded.error());
            }
        }

        if (!desc.debugName.empty()) {
            Debug::SetObjectName(_device, reinterpret_cast<uint64_t>(imgRes->Handle()), VK_OBJECT_TYPE_IMAGE, desc.debugName, _addressTracker);
        }

        return TextureResource {
            .image  = std::move(*imgRes),
            .view   = view,
            .extent = {desc.width, desc.height, 1}
        };
    }

    [[nodiscard]] auto Upload3D(const Upload3DDesc& desc) const noexcept -> std::expected<TextureResource, ErrorCode> {
        const size_t byteSize = static_cast<size_t>(desc.width) * desc.height * desc.depth * 4;

        const ImageConfig imageConfig = ImageConfig::Texture3D(
            {desc.width, desc.height, desc.depth}, desc.format, ImageUsage::Sampled | ImageUsage::TransferDst
        );
        auto imgRes = Image::Create(_allocator, imageConfig);
        if (!imgRes) return std::unexpected(imgRes.error());
        ZHLN::defer _([&] { _allocator.DestroyImage(*imgRes); });

        const ImageView view = imgRes->View();

        auto stagingAlloc = _staging.Allocate(byteSize);
        if (!stagingAlloc) {
            return std::unexpected(stagingAlloc.error());
        }
        std::memcpy(stagingAlloc->mappedData, desc.data, byteSize);

        if (auto uploaded = ExecuteImmediate(_cmdRing, _staging, [&](VkCommandBuffer cmd) {
            view.DiscardTo<VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL>(cmd);
            const VkBufferImageCopy2 region = {
                .sType             = VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2,
                .pNext             = nullptr,
                .bufferOffset      = stagingAlloc->slice.offset,
                .bufferRowLength   = 0,
                .bufferImageHeight = 0,
                .imageSubresource  = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .mipLevel = 0, .baseArrayLayer = 0, .layerCount = 1},
                .imageOffset       = {0, 0, 0},
                .imageExtent       = {desc.width, desc.height, desc.depth},
            };
            CopyBufferToImage(cmd, stagingAlloc->slice.buffer, imgRes->Handle(), region);
            view.Transition<VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL>(cmd);
        }); !uploaded) [[unlikely]] {
            return std::unexpected(uploaded.error());
        }

        if (!desc.debugName.empty()) {
            Debug::SetObjectName(_device, reinterpret_cast<uint64_t>(imgRes->Handle()), VK_OBJECT_TYPE_IMAGE, desc.debugName, _addressTracker);
        }

        return TextureResource {
            .image  = std::move(*imgRes),
            .view   = view,
            .extent = {desc.width, desc.height, desc.depth}
        };
    }

    [[nodiscard]] auto UploadCube(const UploadCubeDesc& desc) const noexcept -> std::expected<TextureResource, ErrorCode> {
        const size_t faceBytes  = static_cast<size_t>(desc.size) * desc.size * 4;
        const size_t totalBytes = faceBytes * 6;

        const ImageConfig imageConfig = ImageConfig::Cube(desc.size, desc.format, ImageUsage::Sampled | ImageUsage::TransferDst);
        auto imgRes = Image::Create(_allocator, imageConfig);
        if (!imgRes) return std::unexpected(imgRes.error());
        ZHLN::defer _([&] { _allocator.DestroyImage(*imgRes); });

        const ImageView view = imgRes->View();

        auto stagingAlloc = _staging.Allocate(totalBytes);
        if (!stagingAlloc) {
            return std::unexpected(stagingAlloc.error());
        }

        for (uint32_t i = 0; i < 6; ++i) {
            std::memcpy(static_cast<char*>(stagingAlloc->mappedData) + (i * faceBytes), desc.faceData[i], faceBytes);
        }

        if (auto uploaded = ExecuteImmediate(_cmdRing, _staging, [&](VkCommandBuffer cmd) {
            view.DiscardTo<VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL>(cmd);
            auto regions = CreateCopyRegions<6>(stagingAlloc->slice.offset, faceBytes, {.width = desc.size, .height = desc.size, .depth = 1});
            CopyBufferToImage<6>(cmd, stagingAlloc->slice.buffer, imgRes->Handle(), regions);
            view.Transition<VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL>(cmd);
        }); !uploaded) [[unlikely]] {
            return std::unexpected(uploaded.error());
        }

        if (!desc.debugName.empty()) {
            Debug::SetObjectName(_device, reinterpret_cast<uint64_t>(imgRes->Handle()), VK_OBJECT_TYPE_IMAGE, desc.debugName, _addressTracker);
        }

        return TextureResource {
            .image  = std::move(*imgRes),
            .view   = view,
            .extent = {desc.size, desc.size, 1}
        };
    }

  private:
    VkDevice                                _device;
    GPUAddressTracker*                      _addressTracker;
    Queue<QueueTags::Graphics>              _graphicsQueue;
    Allocator&                            _allocator;
    StagingRingBuffer&                    _staging;
    CommandRing<QueueTags::Graphics, 8>&  _cmdRing;
};

}
