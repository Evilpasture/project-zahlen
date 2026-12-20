// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include "Vulkan/Core/CommandBuffer.hpp"
#include "Vulkan/Core/ExecutableCommands.hpp"
#include "Vulkan/Core/QueueTag.hpp"
#include <Core/Error.hpp>
#include <cstdint>
#include <expected>
#include <type_traits>
#include <utility>

// The tag the recorder carries is the tag of the buffer it was begun on, and it
// is the tag of the ExecutableCommands it hands back. Nothing in between erases
// it, so the queue that ends up submitting it has to agree.
//
// Both Begin overloads exist on purpose: Begin(CommandBuffer<Tag>) is what a
// pool hands out and keeps the tag, Begin(VkCommandBuffer) is for the secondaries
// ParallelCommandRecorder begins from raw handles, and it falls back to the
// default tag because those are graphics-pool buffers by construction.

namespace ZHLN::Vk {

template <SubmittableQueueTag Tag = QueueTags::Graphics>
class CommandRecorder {
  public:
    using TagType = Tag;

    CommandRecorder() = delete;
    ~CommandRecorder() noexcept = default;
    CommandRecorder(const CommandRecorder&) = delete;
    auto operator=(const CommandRecorder&) -> CommandRecorder& = delete;
    CommandRecorder(CommandRecorder&& other) noexcept: _cmd(std::exchange(other._cmd, VK_NULL_HANDLE)) {}

    auto operator=(CommandRecorder&&) -> CommandRecorder& = delete;

    [[nodiscard]] static auto Begin(
        CommandBuffer<Tag> cmd, VkCommandBufferUsageFlags flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
        const VkCommandBufferInheritanceInfo* inheritance = nullptr
    ) noexcept -> std::expected<CommandRecorder, ErrorCode> {
        return Begin(cmd.handle, flags, inheritance);
    }

    [[nodiscard]] static auto Begin(
        VkCommandBuffer cmd, VkCommandBufferUsageFlags flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
        const VkCommandBufferInheritanceInfo* inheritance = nullptr
    ) noexcept -> std::expected<CommandRecorder, ErrorCode> {
        if (cmd == VK_NULL_HANDLE) {
            return std::unexpected(CommandRecordingError::NullCommandBuffer);
        }
        const VkCommandBufferBeginInfo info {
            .sType            = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .flags            = flags,
            .pInheritanceInfo = inheritance,
        };
        if (const VkResult res = vkBeginCommandBuffer(cmd, &info); res != VK_SUCCESS) {
            // Hand the buffer back in a reusable state. The reset's own result is
            // not actionable: a device loss or a buffer still pending shows up in
            // the error this function is already returning.
            (void) vkResetCommandBuffer(cmd, 0);
            if (res == VK_ERROR_DEVICE_LOST) {
                return std::unexpected(CommandRecordingError::DeviceLost);
            }
            return std::unexpected(CommandRecordingError::BeginFailed);
        }
        return CommandRecorder {cmd};
    }

    [[nodiscard]] auto Handle() const noexcept -> VkCommandBuffer {
        return _cmd;
    }
    [[nodiscard]] auto IsRecording() const noexcept -> bool {
        return _cmd != VK_NULL_HANDLE;
    }
    explicit operator bool() const noexcept {
        return IsRecording();
    }

    [[nodiscard]] auto End() && noexcept -> std::expected<ExecutableCommands<Tag>, ErrorCode> {
        if (_cmd == VK_NULL_HANDLE) {
            return std::unexpected(CommandRecordingError::NotRecording);
        }
        const VkCommandBuffer cmd = std::exchange(_cmd, VK_NULL_HANDLE);
        if (const VkResult res = vkEndCommandBuffer(cmd); res != VK_SUCCESS) {
            (void) vkResetCommandBuffer(cmd, 0); // reusable again; see Begin()
            if (res == VK_ERROR_DEVICE_LOST) {
                return std::unexpected(CommandRecordingError::DeviceLost);
            }
            return std::unexpected(CommandRecordingError::EndFailed);
        }
        return ExecutableCommands<Tag> {cmd};
    }

    void Abort() && noexcept {
        // Aborting is best-effort by contract: the buffer goes back to the pool in
        // whatever state the reset leaves it, and the caller has already abandoned
        // the recording.
        if (const VkCommandBuffer cmd = std::exchange(_cmd, VK_NULL_HANDLE); cmd != VK_NULL_HANDLE) {
            (void) vkResetCommandBuffer(cmd, 0);
        }
    }

  private:
    explicit CommandRecorder(VkCommandBuffer cmd) noexcept: _cmd(cmd) {}
    VkCommandBuffer _cmd = VK_NULL_HANDLE;
};

static_assert(!std::is_default_constructible_v<CommandRecorder<>>);
static_assert(!std::is_copy_constructible_v<CommandRecorder<>> && !std::is_copy_assignable_v<CommandRecorder<>>);
static_assert(std::is_nothrow_move_constructible_v<CommandRecorder<>> && !std::is_move_assignable_v<CommandRecorder<>>);
static_assert(std::is_nothrow_destructible_v<CommandRecorder<>>);
static_assert(!std::is_same_v<CommandRecorder<QueueTags::Graphics>, CommandRecorder<QueueTags::Compute>>);

} // namespace ZHLN::Vk
