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
    const bool descriptorHeapEnabled,
    const bool meshShaderEnabled,
    const bool rayTracingEnabled
) noexcept:
    _handle(handle),
    _graphicsQueue(graphics),
    _presentQueue(present),
    _transferQueue(transfer),
    _computeQueue(compute),
    _descriptorHeapEnabled(descriptorHeapEnabled),
    _meshShaderEnabled(meshShaderEnabled),
    _rayTracingEnabled(rayTracingEnabled) {}

LogicalDevice::~LogicalDevice() noexcept {
    Reset();
}

LogicalDevice::LogicalDevice(LogicalDevice&& other) noexcept:
    _handle(std::exchange(other._handle, VK_NULL_HANDLE)),
    _graphicsQueue(std::exchange(other._graphicsQueue, Queue<QueueTags::Graphics> {})),
    _presentQueue(std::exchange(other._presentQueue, Queue<QueueTags::Present> {})),
    _transferQueue(std::exchange(other._transferQueue, Queue<QueueTags::Transfer> {})),
    _computeQueue(std::exchange(other._computeQueue, Queue<QueueTags::Compute> {})),
    _descriptorHeapEnabled(std::exchange(other._descriptorHeapEnabled, false)),
    _meshShaderEnabled(std::exchange(other._meshShaderEnabled, false)),
    _rayTracingEnabled(std::exchange(other._rayTracingEnabled, false)) {}

auto LogicalDevice::operator=(LogicalDevice&& other) noexcept -> LogicalDevice& {
    if (this != &other) {
        Reset();
        _handle                = std::exchange(other._handle, VK_NULL_HANDLE);
        _graphicsQueue         = std::exchange(other._graphicsQueue, Queue<QueueTags::Graphics> {});
        _presentQueue          = std::exchange(other._presentQueue, Queue<QueueTags::Present> {});
        _transferQueue         = std::exchange(other._transferQueue, Queue<QueueTags::Transfer> {});
        _computeQueue          = std::exchange(other._computeQueue, Queue<QueueTags::Compute> {});
        _descriptorHeapEnabled = std::exchange(other._descriptorHeapEnabled, false);
        _meshShaderEnabled     = std::exchange(other._meshShaderEnabled, false);
        _rayTracingEnabled     = std::exchange(other._rayTracingEnabled, false);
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
    _descriptorHeapEnabled = false;
    _meshShaderEnabled     = false;
    _rayTracingEnabled     = false;
}

} // namespace ZHLN::Vk
