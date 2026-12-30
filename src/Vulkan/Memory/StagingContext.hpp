// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include "Vulkan/Core/Handles.hpp"
#include <Zahlen/Core/Description.hpp>
#include <Core/Error.hpp>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <type_traits>
#include <vector>
#include "Vulkan/Core/Context.hpp"
#include "Vulkan/Execution/RenderQueue.hpp"
#include "Vulkan/Execution/CommandPool.hpp"

namespace ZHLN::Vk {

enum class StagingError : uint8_t {
    OutOfHostMemory ZHLN_ANNOTATION(ZHLN::Description<"Host memory allocation failed for staging buffer">{}) = 1,
    OutOfDeviceMemory ZHLN_ANNOTATION(ZHLN::Description<"Device/Host-visible VRAM allocation failed for staging buffer">{}),
    MemoryMappingFailed ZHLN_ANNOTATION(ZHLN::Description<"Failed to map staging buffer CPU pointer">{}),
    StagingSpaceExhausted ZHLN_ANNOTATION(ZHLN::Description<"Staging ring buffer has no room for this upload">{}),
    InvalidBufferDimensions ZHLN_ANNOTATION(ZHLN::Description<"Image upload byte size or dimensions exceed limit">{}),
};

class Allocator;

/// Declared where it is used rather than included: a staging context only ever
/// owns untyped staging buffers.
template <typename T>
class TypedBuffer;
using Buffer = TypedBuffer<void>;

class StagingContext;

class SubmittedStagingWork {
  public:
    SubmittedStagingWork() = delete;
    ~SubmittedStagingWork() noexcept;
    SubmittedStagingWork(const SubmittedStagingWork&) = delete;
    auto operator=(const SubmittedStagingWork&) -> SubmittedStagingWork& = delete;
    SubmittedStagingWork(SubmittedStagingWork&& other) noexcept;
    auto operator=(SubmittedStagingWork&&) -> SubmittedStagingWork& = delete;

    void Wait() const noexcept;
    // Skip the blocking timeline wait in the destructor when the owning device
    // has already been reported lost (destroying pools/buffers/semaphores after
    // VK_ERROR_DEVICE_LOST is valid without waiting).
    void SkipWaitOnDestroy() noexcept {
        _waitOnDestroy = false;
    }

  private:
    friend class StagingContext;
    SubmittedStagingWork(
        Allocator&                         allocator,
        VkDevice                           device,
        Queue<QueueTags::Graphics>         graphicsQueue,
        CommandPool<QueueTags::Graphics>&& pool,
        std::vector<Buffer>                buffers,
        Semaphore                          timeline
    ) noexcept;

    Allocator*                       _allocator;
    VkDevice                         _device;
    Queue<QueueTags::Graphics>       _graphicsQueue;
    CommandPool<QueueTags::Graphics> _cmdPool;
    std::vector<Buffer>              _stagingBuffers;
    Semaphore                        _timeline;
    bool                             _waitOnDestroy = true;
};

class StagingContext {
  public:
    StagingContext() = delete;
    ~StagingContext() noexcept;
    StagingContext(const StagingContext&) = delete;
    auto operator=(const StagingContext&) -> StagingContext& = delete;
    StagingContext(StagingContext&& other) noexcept;
    auto operator=(StagingContext&&) -> StagingContext& = delete;

    [[nodiscard]] static auto Begin(Allocator& allocator, VkDevice device, Queue<QueueTags::Graphics> graphicsQueue) noexcept -> std::expected<StagingContext, ErrorCode>;

    [[nodiscard]] auto
        UploadImage2D(VkImage dstImage, uint32_t w, uint32_t h, uint32_t mipLevels, const void* data, size_t bytes) noexcept -> std::expected<void, ErrorCode>;

    void UploadImage2DBuffer(VkImage dstImage, uint32_t w, uint32_t h, uint32_t mipLevels, VkBuffer stagingBuf, VkDeviceSize offset);
    void UploadPrefilteredCubeMap(VkImage dstImage, VkBuffer stagingBuf, uint32_t baseSize, uint32_t mipLevels);
    void AddBuffer(Buffer&& buf);

    [[nodiscard]] auto ExecuteAsync() && -> std::expected<SubmittedStagingWork, ErrorCode>;
    void Abort() && noexcept;

  private:
    StagingContext(Allocator& allocator, VkDevice device, Queue<QueueTags::Graphics> graphicsQueue, CommandPool<QueueTags::Graphics>&& pool, CommandRecorder<>&& recorder) noexcept;

    Allocator*                       _allocator;
    VkDevice                         _device;
    Queue<QueueTags::Graphics>       _graphicsQueue;
    CommandPool<QueueTags::Graphics> _cmdPool;
    CommandRecorder<>                _recorder;
    std::vector<Buffer>              _stagingBuffers;
};

static_assert(!std::is_default_constructible_v<StagingContext> && !std::is_move_assignable_v<StagingContext>);
static_assert(std::is_nothrow_move_constructible_v<StagingContext>);
static_assert(!std::is_default_constructible_v<SubmittedStagingWork> && !std::is_move_assignable_v<SubmittedStagingWork>);
static_assert(std::is_nothrow_move_constructible_v<SubmittedStagingWork>);

}
