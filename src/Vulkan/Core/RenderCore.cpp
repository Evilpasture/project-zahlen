// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Vulkan/Core/RenderCore.hpp"
#include <Core/ErrorCode.hpp>

namespace ZHLN::Vk {

std::expected<void, QueueError> WaitIdle(const VkDevice device) noexcept {
    const VkResult result = vkDeviceWaitIdle(device);
    if (result != VK_SUCCESS) {
        return std::unexpected(MapQueueResult(result));
    }
    return {};
}

} // namespace ZHLN::Vk
