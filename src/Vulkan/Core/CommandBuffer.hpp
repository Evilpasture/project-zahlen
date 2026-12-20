// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include "Vulkan/Core/QueueTag.hpp"
#include <type_traits>

// The handle a CommandPool hands out. It carries the tag of the queue its pool
// was created for, so a buffer recorded for the compute queue is a different
// type from one recorded for the graphics queue, and the submit that takes it
// can say so.
//
// Two words, trivially copyable, aggregate-initialized from the handle.

namespace ZHLN::Vk {

template <SubmittableQueueTag Tag>
struct CommandBuffer {
    VkCommandBuffer handle = VK_NULL_HANDLE;
    using TagType = Tag;

    constexpr operator VkCommandBuffer() const noexcept {
        return handle;
    }
    [[nodiscard]] constexpr auto Valid() const noexcept -> bool {
        return handle != VK_NULL_HANDLE;
    }
};

static_assert(sizeof(CommandBuffer<QueueTags::Graphics>) == sizeof(VkCommandBuffer), "CommandBuffer adds no state to the handle.");
static_assert(std::is_trivially_copyable_v<CommandBuffer<QueueTags::Compute>>);
static_assert(!std::is_same_v<CommandBuffer<QueueTags::Graphics>, CommandBuffer<QueueTags::Compute>>);

} // namespace ZHLN::Vk
