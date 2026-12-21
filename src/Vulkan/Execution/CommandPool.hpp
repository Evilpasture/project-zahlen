// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include "Vulkan/Execution/RenderQueue.hpp"

#include <Zahlen/Core/Description.hpp>
#include <Core/Error.hpp>
#include <Core/EngineLog.hpp>
#include <array>
#include <cstdint>
#include <expected>
#include <vector>

namespace ZHLN::Vk {

enum class CommandPoolError : uint8_t {
    PoolNotReady ZHLN_ANNOTATION(ZHLN::Description<"Command pool device handle is not initialized">{}) = 1,
    NullDevice ZHLN_ANNOTATION(ZHLN::Description<"Cannot create a command pool with a null device">{}),
    CreationFailed   ZHLN_ANNOTATION(ZHLN::Description<"Command pool creation failed">{}),
    AllocationFailed ZHLN_ANNOTATION(ZHLN::Description<"Command buffer allocation failed">{}),
    ResetFailed      ZHLN_ANNOTATION(ZHLN::Description<"Command pool reset failed">{}),
    // Only Reset is a per-frame call whose caller checks; Create and
    // Allocate fail at startup, where there is nothing to recover into.
    DeviceLost ZHLN_ANNOTATION(ZHLN::Description<"The graphics device was lost (VK_ERROR_DEVICE_LOST)">{}),
};

template <SubmittableQueueTag Tag = QueueTags::Graphics>
class CommandPool {
  public:
    CommandPool() noexcept = default;
    ~CommandPool() noexcept;

    CommandPool(const CommandPool&)                    = delete;
    auto operator=(const CommandPool&) -> CommandPool& = delete;

    CommandPool(CommandPool&& other) noexcept;
    auto operator=(CommandPool&& other) noexcept -> CommandPool&;

    // The family comes from the queue, so a pool cannot be created for a family
    // its queue does not belong to.
    [[nodiscard]] static auto Create(VkDevice device, Queue<Tag> queue) noexcept -> std::expected<CommandPool, ErrorCode>;

    [[nodiscard]] auto Valid() const noexcept -> bool {
        return _device != VK_NULL_HANDLE && _pool != VK_NULL_HANDLE;
    }
    explicit operator bool() const noexcept {
        return Valid();
    }

    [[nodiscard]] auto EnsureValid() const noexcept -> std::expected<void, ErrorCode>;
    [[nodiscard]] auto Allocate(uint32_t count) noexcept -> std::expected<void, ErrorCode>;
    [[nodiscard]] auto AllocateSecondary(uint32_t count) noexcept -> std::expected<void, ErrorCode>;
    [[nodiscard]] auto Reset(VkCommandPoolResetFlags flags = 0) noexcept -> std::expected<void, ErrorCode>;

    [[nodiscard]] auto operator[](uint32_t index) const noexcept -> Vk::CommandBuffer<Tag> {
        ZHLN::Assert(index < _buffers.size(), "Command buffer index out of range");
        return Vk::CommandBuffer<Tag> {_buffers[index]};
    }
    [[nodiscard]] auto Size() const noexcept -> size_t {
        return _buffers.size();
    }

  private:
    [[nodiscard]] auto AllocateLevel(uint32_t count, VkCommandBufferLevel level) noexcept -> std::expected<void, ErrorCode>;
    void Destroy() noexcept;

    VkDevice                     _device = VK_NULL_HANDLE;
    VkCommandPool                _pool   = VK_NULL_HANDLE;
    std::vector<VkCommandBuffer> _buffers;
};

template <uint32_t N, SubmittableQueueTag Tag = QueueTags::Graphics>
    requires(N > 0)
class CommandPools {
  public:
    CommandPools() noexcept = default;

    [[nodiscard]] static auto Create(VkDevice device, Queue<Tag> queue, uint32_t buffersPerPool = 1) noexcept
        -> std::expected<CommandPools, ErrorCode>;

    [[nodiscard]] auto operator[](uint32_t frame) noexcept -> CommandPool<Tag>& {
        return _pools[frame % N];
    }
    [[nodiscard]] auto operator[](uint32_t frame) const noexcept -> const CommandPool<Tag>& {
        return _pools[frame % N];
    }
    [[nodiscard]] auto Cmd(uint32_t frame) const noexcept -> Vk::CommandBuffer<Tag> {
        return _pools[frame % N][0];
    }
    [[nodiscard]] auto Valid() const noexcept -> bool {
        for (const auto& pool: _pools) {
            if (!pool.Valid()) {
                return false;
            }
        }
        return true;
    }

  private:
    std::array<CommandPool<Tag>, N> _pools {};
};

} // namespace ZHLN::Vk

#include "Vulkan/Execution/CommandPool.inl"
