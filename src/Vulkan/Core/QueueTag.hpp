// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include <concepts>
#include <type_traits>

// The vocabulary a queue role is spelled in. It lives apart from Queue so that
// the types which only need to name a role -- CommandBuffer, CommandPool,
// CommandRing, ExecutableCommands -- depend on the tags without depending on
// the queue that carries them.
//
// A subsystem that needs its own role declares a tag next to itself; nothing
// here changes for it to work with any of those types.

namespace ZHLN::Vk {

template <typename T>
concept QueueTag = std::is_empty_v<T> && requires {
    { T::can_submit } -> std::convertible_to<bool>;
    { T::can_present } -> std::convertible_to<bool>;
};

template <typename T>
concept SubmittableQueueTag = QueueTag<T> && T::can_submit;

template <typename T>
concept PresentableQueueTag = QueueTag<T> && T::can_present;

// The tag a submission carries has to be the tag of the queue it goes to. Named
// so the diagnostic says which two tags disagreed instead of listing constraints.
template <typename CommandsTag, typename QueueTagT>
concept SameCommands = std::same_as<CommandsTag, QueueTagT>;

namespace QueueTags {

struct Graphics {
    static constexpr bool can_submit  = true;
    static constexpr bool can_present = false;
};

struct Compute {
    static constexpr bool can_submit  = true;
    static constexpr bool can_present = false;
};

struct Transfer {
    static constexpr bool can_submit  = true;
    static constexpr bool can_present = false;
};

// Not a VK_QUEUE_*_BIT capability: surface support is a property of the device,
// so this tag exists to keep the two arguments of Present() apart.
struct Present {
    static constexpr bool can_submit  = false;
    static constexpr bool can_present = true;
};

} // namespace QueueTags

} // namespace ZHLN::Vk
