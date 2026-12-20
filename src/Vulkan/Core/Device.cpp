// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Vulkan/Core/Device.hpp"
#include <utility>

namespace ZHLN::Vk {

LogicalDevice::LogicalDevice(
    const VkDevice                   handle,
    const Queue<QueueTags::Graphics> graphics,
    const Queue<QueueTags::Present>  present,
    const Queue<QueueTags::Transfer> transfer,
    const Queue<QueueTags::Compute>  compute,
    const DeviceCaps                 capabilities
) noexcept:
    _handle(handle),
    _graphicsQueue(graphics),
    _presentQueue(present),
    _transferQueue(transfer),
    _computeQueue(compute),
    _capabilities(capabilities) {}

LogicalDevice::~LogicalDevice() noexcept {
    Reset();
}

LogicalDevice::LogicalDevice(LogicalDevice&& other) noexcept:
    _handle(std::exchange(other._handle, VK_NULL_HANDLE)),
    _graphicsQueue(std::exchange(other._graphicsQueue, Queue<QueueTags::Graphics> {})),
    _presentQueue(std::exchange(other._presentQueue, Queue<QueueTags::Present> {})),
    _transferQueue(std::exchange(other._transferQueue, Queue<QueueTags::Transfer> {})),
    _computeQueue(std::exchange(other._computeQueue, Queue<QueueTags::Compute> {})),
    _capabilities(std::exchange(other._capabilities, DeviceCaps::None)) {}

auto LogicalDevice::operator=(LogicalDevice&& other) noexcept -> LogicalDevice& {
    if (this != &other) {
        Reset();
        _handle                = std::exchange(other._handle, VK_NULL_HANDLE);
        _graphicsQueue         = std::exchange(other._graphicsQueue, Queue<QueueTags::Graphics> {});
        _presentQueue          = std::exchange(other._presentQueue, Queue<QueueTags::Present> {});
        _transferQueue         = std::exchange(other._transferQueue, Queue<QueueTags::Transfer> {});
        _computeQueue          = std::exchange(other._computeQueue, Queue<QueueTags::Compute> {});
        _capabilities          = std::exchange(other._capabilities, DeviceCaps::None);
    }
    return *this;
}

void LogicalDevice::Reset() noexcept {
    if (_handle != VK_NULL_HANDLE) {
        vkDestroyDevice(_handle, nullptr);
    }
    _handle                = VK_NULL_HANDLE;
    _graphicsQueue         = {};
    _presentQueue          = {};
    _transferQueue         = {};
    _computeQueue          = {};
    _capabilities          = DeviceCaps::None;
}

} // namespace ZHLN::Vk
