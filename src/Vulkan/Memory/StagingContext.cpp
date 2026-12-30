// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// clang-format off
#include "Vulkan/Rendering.hpp"
// clang-format on
#include "Vulkan/Memory/StagingContext.hpp"
#include "Vulkan/Memory/Allocator.hpp"
#include <Zahlen/Core/Defer.hpp>
#include <Core/ErrorCode.hpp>
#include <cstring>
#include <utility>

namespace ZHLN::Vk {

SubmittedStagingWork::SubmittedStagingWork(
    Allocator&                         allocator,
    VkDevice                           device,
    Queue<QueueTags::Graphics>         graphicsQueue,
    CommandPool<QueueTags::Graphics>&& pool,
    std::vector<Buffer>                buffers,
    Semaphore                          timeline
) noexcept: _allocator(&allocator), _device(device), _graphicsQueue(graphicsQueue), _cmdPool(std::move(pool)), _stagingBuffers(std::move(buffers)), _timeline(std::move(timeline)) {
}

SubmittedStagingWork::SubmittedStagingWork(SubmittedStagingWork&& other) noexcept:
    _allocator(other._allocator), _device(other._device), _graphicsQueue(other._graphicsQueue), _cmdPool(std::move(other._cmdPool)), _stagingBuffers(std::move(other._stagingBuffers)),
    _timeline(std::move(other._timeline)), _waitOnDestroy(other._waitOnDestroy) {
}

SubmittedStagingWork::~SubmittedStagingWork() noexcept {
    if (_waitOnDestroy) {
        Wait();
    }
    for (auto& buffer: _stagingBuffers) {
        _allocator->DestroyBuffer(buffer);
    }
    // No manual vkDestroySemaphore: _timeline is an owning Vk::Semaphore and
    // destroys itself once this destructor body has drained the timeline above.
}

void SubmittedStagingWork::Wait() const noexcept {
    if (!_timeline.Valid()) {
        return;
    }
    constexpr uint64_t        value = 1;
    const VkSemaphore         raw   = _timeline.Get();
    const VkSemaphoreWaitInfo wait {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1, .pSemaphores = &raw, .pValues = &value};
    vkWaitSemaphores(_device, &wait, UINT64_MAX);
}

StagingContext::StagingContext(Allocator& allocator, VkDevice device, Queue<QueueTags::Graphics> graphicsQueue, CommandPool<QueueTags::Graphics>&& pool, CommandRecorder<>&& recorder) noexcept:
    _allocator(&allocator), _device(device), _graphicsQueue(graphicsQueue), _cmdPool(std::move(pool)), _recorder(std::move(recorder)) {
}

StagingContext::StagingContext(StagingContext&& other) noexcept:
    _allocator(other._allocator), _device(other._device), _graphicsQueue(other._graphicsQueue), _cmdPool(std::move(other._cmdPool)), _recorder(std::move(other._recorder)),
    _stagingBuffers(std::move(other._stagingBuffers)) {
}

StagingContext::~StagingContext() noexcept {
    std::move(*this).Abort();
    for (auto& buffer: _stagingBuffers) {
        _allocator->DestroyBuffer(buffer);
    }
}

void StagingContext::Abort() && noexcept {
    std::move(_recorder).Abort();
}

auto StagingContext::Begin(Allocator& allocator, VkDevice device, Queue<QueueTags::Graphics> graphicsQueue) noexcept -> std::expected<StagingContext, ErrorCode> {
    auto poolRes = CommandPool<QueueTags::Graphics>::Create(device, graphicsQueue);
    if (!poolRes) [[unlikely]] {
        return std::unexpected(poolRes.error());
    }
    auto pool = std::move(*poolRes);
    if (auto allocated = pool.Allocate(1); !allocated) [[unlikely]] {
        return std::unexpected(allocated.error());
    }
    auto recording = CommandRecorder<>::Begin(pool[0]);
    if (!recording) {
        return std::unexpected(recording.error());
    }
    return StagingContext {allocator, device, graphicsQueue, std::move(pool), std::move(*recording)};
}

auto StagingContext::UploadImage2D(VkImage dstImage, uint32_t w, uint32_t h, uint32_t mipLevels, const void* data, size_t bytes) noexcept
    -> std::expected<void, ErrorCode> {
    return Buffer::Create(*_allocator, bytes, BufferUsage::TransferSrc, MemoryUsage::CPUOnly)
        .and_then([&, dstImage, w, h, mipLevels, data, bytes](auto&& staging) -> std::expected<void, ErrorCode> {
            defer _([&] { _allocator->DestroyBuffer(staging); });
            auto  mapped = staging.Map(*_allocator);
            if (!mapped) {
                return std::unexpected(mapped.error());
            }
            std::memcpy(mapped->Data(), data, bytes);

            UploadImage2DBuffer(dstImage, w, h, mipLevels, staging.Handle(), 0);
            _stagingBuffers.push_back(std::forward<decltype(staging)>(staging));
            return {};
        });
}

void StagingContext::UploadImage2DBuffer(VkImage dstImage, uint32_t w, uint32_t h, uint32_t mipLevels, VkBuffer stagingBuf, VkDeviceSize offset) {
    const VkImageSubresourceRange allMipsRange {
        .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
        .baseMipLevel   = 0,
        .levelCount     = mipLevels,
        .baseArrayLayer = 0,
        .layerCount     = 1,
    };
    ImageBarrier::DiscardTo<VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL>(dstImage, allMipsRange).Record(_recorder.Handle());

    const VkBufferImageCopy2 region {
        .sType             = VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2,
        .bufferOffset      = offset,
        .bufferRowLength   = 0,
        .bufferImageHeight = 0,
        .imageSubresource =
            {
                .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
                .mipLevel       = 0,
                .baseArrayLayer = 0,
                .layerCount     = 1,
            },
        .imageOffset = {},
        .imageExtent = {w, h, 1},
    };
    CopyBufferToImage(_recorder.Handle(), stagingBuf, dstImage, region);

    if (mipLevels > 1) {
        GenerateMipmaps(_recorder.Handle(), dstImage, w, h, mipLevels, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT);
    } else {
        ImageBarrier::Transition<VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL>(dstImage, allMipsRange)
            .Record(_recorder.Handle());
    }
}

void StagingContext::UploadPrefilteredCubeMap(VkImage dstImage, VkBuffer stagingBuf, uint32_t baseSize, uint32_t mipLevels) {
    const VkImageSubresourceRange cubeRange {
        .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
        .baseMipLevel   = 0,
        .levelCount     = mipLevels,
        .baseArrayLayer = 0,
        .layerCount     = 6,
    };
    ImageBarrier::DiscardTo<VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL>(dstImage, cubeRange).Record(_recorder.Handle());

    size_t current_offset = 0;
    for (uint32_t mip = 0; mip < mipLevels; ++mip) {
        uint32_t mip_size  = baseSize >> mip;
        auto     face_size = static_cast<size_t>(mip_size) * mip_size * 4;

        for (uint32_t face = 0; face < 6; ++face) {
            VkBufferImageCopy2 region = {
                .sType             = VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2,
                .pNext             = {},
                .bufferOffset      = current_offset + (face * face_size),
                .bufferRowLength   = {},
                .bufferImageHeight = {},
                .imageSubresource  = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .mipLevel = mip, .baseArrayLayer = face, .layerCount = 1},
                .imageOffset       = {},
                .imageExtent       = {.width = mip_size, .height = mip_size, .depth = 1},
            };

            CopyBufferToImage(_recorder.Handle(), stagingBuf, dstImage, region);
        }
        current_offset += (face_size * 6);
    }

    ImageBarrier::Transition<VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL>(dstImage, cubeRange)
        .Record(_recorder.Handle());
}

void StagingContext::AddBuffer(Buffer&& buf) {
    _stagingBuffers.push_back(std::move(buf));
}

auto StagingContext::ExecuteAsync() && -> std::expected<SubmittedStagingWork, ErrorCode> {
    auto executable = std::move(_recorder).End();
    if (!executable) {
        return std::unexpected(executable.error());
    }

    auto timeline = Semaphore::CreateTimeline(_device);
    if (!timeline) [[unlikely]] {
        return std::unexpected(timeline.error());
    }
    const auto signal = SemaphoreSubmit::Timeline(*timeline, 1, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT);
    if (auto result = _graphicsQueue.Submit(std::move(*executable), {}, std::span<const SemaphoreSubmit> {&signal, 1}); !result) {
        // Drain the queue before the owning handle destroys the semaphore; the
        // submission may have been accepted even though the call reported failure.
        const auto idle = _graphicsQueue.WaitIdle();
        if (!idle) {
            return std::unexpected(idle.error());
        }
        return std::unexpected(result.error());
    }
    return SubmittedStagingWork {*_allocator, _device, _graphicsQueue, std::move(_cmdPool), std::move(_stagingBuffers), std::move(*timeline)};
}

} // namespace ZHLN::Vk
