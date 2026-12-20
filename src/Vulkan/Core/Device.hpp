// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include "Vulkan/Core/DeviceCaps.hpp"
#include "Vulkan/Core/Queue.hpp"

namespace ZHLN::Vk {

using ZHLN::HasFlag;

class LogicalDevice {
  public:
    LogicalDevice() noexcept = default;
    LogicalDevice(
        VkDevice                        handle,
        Queue<QueueTags::Graphics>      graphics,
        Queue<QueueTags::Present>       present,
        Queue<QueueTags::Transfer>      transfer,
        Queue<QueueTags::Compute>       compute,
        DeviceCaps                      capabilities
    ) noexcept;
    ~LogicalDevice() noexcept;

    LogicalDevice(const LogicalDevice&)                    = delete;
    auto operator=(const LogicalDevice&) -> LogicalDevice& = delete;

    LogicalDevice(LogicalDevice&& other) noexcept;
    auto operator=(LogicalDevice&& other) noexcept -> LogicalDevice&;

    [[nodiscard]] auto Handle() const noexcept -> VkDevice {
        return _handle;
    }
    [[nodiscard]] auto GraphicsQueue() const noexcept -> Queue<QueueTags::Graphics> {
        return _graphicsQueue;
    }
    [[nodiscard]] auto PresentQueue() const noexcept -> Queue<QueueTags::Present> {
        return _presentQueue;
    }
    [[nodiscard]] auto TransferQueue() const noexcept -> Queue<QueueTags::Transfer> {
        return _transferQueue;
    }
    [[nodiscard]] auto ComputeQueue() const noexcept -> Queue<QueueTags::Compute> {
        return _computeQueue;
    }
    [[nodiscard]] auto Capabilities() const noexcept -> DeviceCaps {
        return _capabilities;
    }
    [[nodiscard]] auto HasCapability(const DeviceCaps capability) const noexcept -> bool {
        return HasFlag(_capabilities, capability);
    }
    [[nodiscard]] auto Valid() const noexcept -> bool {
        return _handle != VK_NULL_HANDLE;
    }

    void Reset() noexcept;

  private:
    VkDevice                   _handle = VK_NULL_HANDLE;
    Queue<QueueTags::Graphics> _graphicsQueue;
    Queue<QueueTags::Present>  _presentQueue;
    Queue<QueueTags::Transfer> _transferQueue;
    Queue<QueueTags::Compute>  _computeQueue;
    DeviceCaps                 _capabilities = DeviceCaps::None;
};

} // namespace ZHLN::Vk
