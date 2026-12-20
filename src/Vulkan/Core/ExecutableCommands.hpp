// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include "Vulkan/Core/QueueTag.hpp"
#include <Zahlen/Core/Description.hpp>
#include <Core/Error.hpp>
#include <cstdint>
#include <expected>
#include <type_traits>
#include <utility>

// What CommandRecorder::End hands back: a buffer that has finished recording and
// can be submitted exactly once. It carries the tag of the queue it was recorded
// for, which is what stops a batch recorded on the compute pool from being
// submitted to the graphics queue -- Queue<Tag>::Submit only accepts the same
// tag back.
//
// It lives beside Queue, not beside the recorder, because Submit is its only
// consumer and Queue is the type that must be able to name it.

namespace ZHLN::Vk {

enum class CommandRecordingError : uint8_t {
    NullCommandBuffer ZHLN_ANNOTATION(ZHLN::Description<"Cannot begin a null command buffer"> {}) = 1,
    NotRecording ZHLN_ANNOTATION(ZHLN::Description<"Command buffer is not recording"> {}),
    NotExecutable ZHLN_ANNOTATION(ZHLN::Description<"Command buffer has not been ended"> {}),
    BeginFailed ZHLN_ANNOTATION(ZHLN::Description<"Beginning command buffer recording failed"> {}),
    EndFailed   ZHLN_ANNOTATION(ZHLN::Description<"Ending command buffer recording failed"> {}),
    DeviceLost  ZHLN_ANNOTATION(ZHLN::Description<"The graphics device was lost (VK_ERROR_DEVICE_LOST)"> {}),
};

template <SubmittableQueueTag Tag>
class CommandRecorder;

template <SubmittableQueueTag Tag = QueueTags::Graphics>
class ExecutableCommands {
  public:
    ExecutableCommands() = delete;
    ~ExecutableCommands() noexcept = default;
    ExecutableCommands(const ExecutableCommands&) = delete;
    auto operator=(const ExecutableCommands&) -> ExecutableCommands& = delete;
    ExecutableCommands(ExecutableCommands&& other) noexcept: _cmd(std::exchange(other._cmd, VK_NULL_HANDLE)) {}
    auto operator=(ExecutableCommands&&) -> ExecutableCommands& = delete;

    using TagType = Tag;

    [[nodiscard]] auto Handle() const noexcept -> VkCommandBuffer {
        return _cmd;
    }
    [[nodiscard]] auto Valid() const noexcept -> bool {
        return _cmd != VK_NULL_HANDLE;
    }
    explicit operator bool() const noexcept {
        return Valid();
    }

  private:
    friend class CommandRecorder<Tag>;
    explicit ExecutableCommands(VkCommandBuffer cmd) noexcept: _cmd(cmd) {}
    VkCommandBuffer _cmd = VK_NULL_HANDLE;
};

static_assert(!std::is_default_constructible_v<ExecutableCommands<>>);
static_assert(!std::is_copy_constructible_v<ExecutableCommands<>> && !std::is_copy_assignable_v<ExecutableCommands<>>);
static_assert(!std::is_move_assignable_v<ExecutableCommands<>>);
static_assert(std::is_nothrow_move_constructible_v<ExecutableCommands<>> && std::is_nothrow_destructible_v<ExecutableCommands<>>);
static_assert(!std::is_constructible_v<ExecutableCommands<>, VkCommandBuffer>);
static_assert(!std::is_same_v<ExecutableCommands<QueueTags::Graphics>, ExecutableCommands<QueueTags::Compute>>);

} // namespace ZHLN::Vk
