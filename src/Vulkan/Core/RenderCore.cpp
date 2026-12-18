// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Vulkan/Core/RenderCore.hpp"
#include <Core/ErrorCode.hpp>

namespace ZHLN::Vk {

std::expected<void, ErrorCode> WaitIdle(const VkDevice device) noexcept {
    const VkResult result = vkDeviceWaitIdle(device);
    if (result != VK_SUCCESS) {
        if (result == VK_ERROR_DEVICE_LOST) {
            return std::unexpected(CallError::DeviceLost);
        }
        return std::unexpected(CallError::VulkanCallFailed);
    }
    return {};
}

} // namespace ZHLN::Vk
