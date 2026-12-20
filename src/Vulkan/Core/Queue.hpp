// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// A Vulkan queue is borrowed from VkDevice, so it is a value: the handle and the
// family index travel together instead of arriving as two separate arguments
// that a call site can pair wrongly. The role is a type, matching the parameter
// CommandPool, CommandBuffer and CommandRing already take; the tag carries its
// own capabilities, so a present queue has no Submit and a graphics queue has
// no Present.
//
// Submit takes an ExecutableCommands<Tag>, so the tag runs unbroken from the
// pool the buffer came from to the queue that submits it: a compute-recorded
// batch cannot be submitted to the graphics queue, and that is a compile error
// rather than a convention.
//
// Two queues that alias the same VkQueue and family (the common single-family
// case) stay distinct types. That catches a role mix-up at compile time, and it
// does not replace the host-side synchronization two threads need before they
// submit to aliasing queues.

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

    // ErrorCode, not QueueError: an empty command buffer is a recording
    // precondition and the result code is the queue domain, so this signature
    // genuinely carries two.
    // CommandsTag is a parameter rather than Tag spelled out because a present
    // queue has to exist without naming ExecutableCommands<Present>: a member whose
    // parameter type is ill-formed for the class does not stay unevaluated behind a
    // requires-clause. SameCommands is what makes a mismatched submit a compile error.
    template <SubmittableQueueTag CommandsTag>
        requires SameCommands<CommandsTag, Tag>
    [[nodiscard]] auto Submit(
        ExecutableCommands<CommandsTag> commands, std::span<const SemaphoreSubmit> waits = {}, std::span<const SemaphoreSubmit> signals = {}
    ) const noexcept -> std::expected<void, ErrorCode> {
        if (!commands) {
            return std::unexpected(CommandRecordingError::NotExecutable);
        }

        // JIT synthesis on the stack: the semantic values become C structs only
        // here, and Vulkan only borrows them for the duration of the call.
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

    // VkResult rather than a domain error: the presentation layer owns what
    // suboptimal and out-of-date mean for a swapchain, and maps them there.
    [[nodiscard]] auto Present(const VkPresentInfoKHR& info) const noexcept -> VkResult
        requires PresentableQueueTag<Tag>
    {
        return vkQueuePresentKHR(_handle, &info);
    }

  private:
    /// Maximum number of wait/signal semaphores the engine ever submits in one call.
    /// Anything beyond this falls back to heap storage ([[unlikely]], never hit today).
    static constexpr size_t kInlineSemaphoreSubmitCapacity = 8;

    /// Synthesizes VkSemaphoreSubmitInfo records on the stack for the duration of
    /// a vkQueueSubmit2 call; the common path allocates nothing.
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
        // Deliberately not value-initialized: the constructor writes every element
        // below _count before Infos() exposes the array, so zeroing would be wasted work.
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

// Tag-erased queue, for the one owner shared by several roles: the staging ring
// buffers are driven by the graphics queue on one path and the transfer queue on
// the other, and turning StagingRingBuffer into a template would ripple through
// every uploader that holds one. It keeps the family so those holders can still
// ask which queue a ring belongs to, and it deliberately has no Submit: the
// caller passes the Queue<Tag> it already has, so the tag survives the trip.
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
