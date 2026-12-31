// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Handle + family travel together; the role is a type. Distinct types for
// aliasing queues do not remove the host-side sync two threads still need.

#include "Vulkan/Header.hpp"

#include "Vulkan/Core/ExecutableCommands.hpp"
#include "Vulkan/Core/QueueError.hpp"
#include "Vulkan/Core/QueueTag.hpp"
#include "Vulkan/Core/SemaphoreSubmit.hpp"
#include <Core/ErrorCode.hpp>
#include <array>
#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <type_traits>
#include <utility>

namespace ZHLN::Vk {

template <QueueTag Tag>
class Queue {
  public:
    using TagType = Tag;

    constexpr Queue() noexcept = default;
    constexpr Queue(VkQueue handle, uint32_t family) noexcept: _handle(handle), _family(family) {}

    [[nodiscard]] constexpr auto Handle() const noexcept -> VkQueue {
        return _handle;
    }
    [[nodiscard]] constexpr auto Family() const noexcept -> uint32_t {
        return _family;
    }
    [[nodiscard]] constexpr auto Valid() const noexcept -> bool {
        return _handle != VK_NULL_HANDLE;
    }
    explicit constexpr operator bool() const noexcept {
        return Valid();
    }

    [[nodiscard]] auto WaitIdle() const noexcept -> std::expected<void, QueueError> {
        const VkResult result = vkQueueWaitIdle(_handle);
        if (result != VK_SUCCESS) {
            return std::unexpected(MapQueueResult(result));
        }
        return {};
    }

    template <SubmittableQueueTag CommandsTag>
        requires SameCommands<CommandsTag, Tag>
    [[nodiscard]] auto Submit(
        ExecutableCommands<CommandsTag> commands, std::span<const SemaphoreSubmit> waits = {}, std::span<const SemaphoreSubmit> signals = {}
    ) const noexcept -> std::expected<void, ErrorCode> {
        if (!commands) {
            return std::unexpected(CommandRecordingError::NotExecutable);
        }

        const SemaphoreSubmitInfos waitInfos(waits);
        const SemaphoreSubmitInfos signalInfos(signals);

        const VkCommandBufferSubmitInfo commandInfo {
            .sType         = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
            .commandBuffer = commands.Handle(),
        };
        return SubmitCommandBuffers(std::span<const VkCommandBufferSubmitInfo> {&commandInfo, 1}, waitInfos.Infos(), signalInfos.Infos());
    }

    template <SubmittableQueueTag CommandsTag>
        requires SameCommands<CommandsTag, Tag>
    [[nodiscard]] auto SubmitAndWait(
        ExecutableCommands<CommandsTag> commands, VkSemaphore waitSemaphore = VK_NULL_HANDLE, uint64_t waitValue = 0,
        VkPipelineStageFlags2 waitStage = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT
    ) const noexcept -> std::expected<void, ErrorCode> {
        const SemaphoreSubmit waitInfo = SemaphoreSubmit::Timeline(waitSemaphore, waitValue, waitStage);
        auto submitted                 = Submit(
            std::move(commands), waitSemaphore != VK_NULL_HANDLE ? std::span<const SemaphoreSubmit> {&waitInfo, 1} : std::span<const SemaphoreSubmit> {}
        );
        if (!submitted) [[unlikely]] {
            return std::unexpected(submitted.error());
        }
        return WaitIdle();
    }

    [[nodiscard]] auto Present(const VkPresentInfoKHR& info) const noexcept -> VkResult
        requires PresentableQueueTag<Tag>
    {
        return vkQueuePresentKHR(_handle, &info);
    }

  private:
    static constexpr size_t kInlineSemaphoreSubmitCapacity = 8;

    class SemaphoreSubmitInfos {
      public:
        explicit SemaphoreSubmitInfos(const std::span<const SemaphoreSubmit> submits) noexcept {
            _count = submits.size();
            if (_count > kInlineSemaphoreSubmitCapacity) [[unlikely]] {
                _heapStorage = std::make_unique<VkSemaphoreSubmitInfo[]>(_count);
                _storage     = _heapStorage.get();
            } else {
                _storage = _inline.data();
            }
            for (size_t i = 0; i < _count; ++i) {
                _storage[i] = submits[i].AsSubmitInfo();
            }
        }

        [[nodiscard]] auto Infos() const noexcept -> std::span<const VkSemaphoreSubmitInfo> {
            return {_storage, _count};
        }

      private:
        // Not value-initialized: the constructor fills every element below _count before exposure.
        std::array<VkSemaphoreSubmitInfo, kInlineSemaphoreSubmitCapacity> _inline;
        std::unique_ptr<VkSemaphoreSubmitInfo[]>                          _heapStorage;
        VkSemaphoreSubmitInfo*                                            _storage = nullptr;
        size_t                                                            _count   = 0;
    };

    [[nodiscard]] auto SubmitCommandBuffers(
        std::span<const VkCommandBufferSubmitInfo> commands, std::span<const VkSemaphoreSubmitInfo> waits, std::span<const VkSemaphoreSubmitInfo> signals
    ) const noexcept -> std::expected<void, ErrorCode> {
        const VkSubmitInfo2 submit {
            .sType                    = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
            .waitSemaphoreInfoCount   = static_cast<uint32_t>(waits.size()),
            .pWaitSemaphoreInfos      = waits.empty() ? nullptr : waits.data(),
            .commandBufferInfoCount   = static_cast<uint32_t>(commands.size()),
            .pCommandBufferInfos      = commands.empty() ? nullptr : commands.data(),
            .signalSemaphoreInfoCount = static_cast<uint32_t>(signals.size()),
            .pSignalSemaphoreInfos    = signals.empty() ? nullptr : signals.data(),
        };

        const VkResult result = vkQueueSubmit2(_handle, 1, &submit, VK_NULL_HANDLE);
        if (result != VK_SUCCESS) [[unlikely]] {
            return std::unexpected(MapQueueResult(result));
        }
        return {};
    }

    VkQueue  _handle = VK_NULL_HANDLE;
    uint32_t _family = UINT32_MAX;
};

struct QueueRef {
    VkQueue  handle = VK_NULL_HANDLE;
    uint32_t family = UINT32_MAX;

    constexpr QueueRef() noexcept = default;

    template <SubmittableQueueTag Tag>
    constexpr QueueRef(Queue<Tag> queue) noexcept: handle(queue.Handle()), family(queue.Family()) {}

    [[nodiscard]] constexpr auto Handle() const noexcept -> VkQueue {
        return handle;
    }
    [[nodiscard]] constexpr auto Family() const noexcept -> uint32_t {
        return family;
    }
    [[nodiscard]] constexpr auto Valid() const noexcept -> bool {
        return handle != VK_NULL_HANDLE;
    }
    explicit constexpr operator bool() const noexcept {
        return Valid();
    }
};

static_assert(sizeof(Queue<QueueTags::Graphics>) == 16, "Queue carries a handle and a family index and nothing else.");
static_assert(sizeof(Queue<QueueTags::Present>) == 16, "Every tag shares the same layout.");
static_assert(sizeof(QueueRef) == 16, "QueueRef is the same two words as the typed queue it erases.");
static_assert(std::is_trivially_copyable_v<Queue<QueueTags::Graphics>>);
static_assert(std::is_trivially_copyable_v<Queue<QueueTags::Present>>);
static_assert(std::is_trivially_copyable_v<QueueRef>);
static_assert(!std::is_constructible_v<QueueRef, VkQueue>, "no raw handle reaches QueueRef");
static_assert(!std::is_constructible_v<QueueRef, Queue<QueueTags::Present>>, "a present queue cannot become a QueueRef");

} // namespace ZHLN::Vk
