// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include "Vulkan/Core/Handles.hpp"
#include <cstdint>
#include <type_traits>

// Compact 24-byte representation of a semaphore synchronization point.
//
// Mirrors the ImageView/GeometryView design: only semantic state is stored and
// the 48-byte VkSemaphoreSubmitInfo (sType/pNext/deviceIndex + padding = 24 dead
// bytes) is synthesized on the stack at the vkQueueSubmit2 boundary.
//
// It sits beside Queue rather than beside the barrier vocabulary because the
// submit signature is what borrows it: Queue<Tag>::Submit takes spans of these.

namespace ZHLN::Vk {

struct SemaphoreSubmit {
    VkSemaphore           semaphore = VK_NULL_HANDLE;                       // 8 bytes
    uint64_t              value     = 0;                                    // 8 bytes (0 => binary semaphore)
    VkPipelineStageFlags2 stage     = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT; // 8 bytes

    // -------------------------------------------------------------------------
    // "Tell, Don't Ask" Factories
    // -------------------------------------------------------------------------
    [[nodiscard]] static constexpr auto
        Binary(VkSemaphore sem, VkPipelineStageFlags2 stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT) noexcept -> SemaphoreSubmit {
        return {.semaphore = sem, .value = 0, .stage = stageMask};
    }

    [[nodiscard]] static constexpr auto
        Timeline(VkSemaphore sem, uint64_t val, VkPipelineStageFlags2 stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT) noexcept -> SemaphoreSubmit {
        return {.semaphore = sem, .value = val, .stage = stageMask};
    }

    // Owning handles are only borrowed here: submitting never takes ownership.
    [[nodiscard]] static constexpr auto
        Binary(const Semaphore& sem, VkPipelineStageFlags2 stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT) noexcept -> SemaphoreSubmit {
        return Binary(sem.Get(), stageMask);
    }

    [[nodiscard]] static constexpr auto
        Timeline(const Semaphore& sem, uint64_t val, VkPipelineStageFlags2 stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT) noexcept -> SemaphoreSubmit {
        return Timeline(sem.Get(), val, stageMask);
    }

    // -------------------------------------------------------------------------
    // Observers
    // -------------------------------------------------------------------------
    [[nodiscard]] constexpr auto Valid() const noexcept -> bool {
        return semaphore != VK_NULL_HANDLE;
    }
    explicit constexpr operator bool() const noexcept {
        return Valid();
    }

    [[nodiscard]] constexpr auto IsTimeline() const noexcept -> bool {
        return value != 0;
    }

    // -------------------------------------------------------------------------
    // JIT Stack Synthesis
    // -------------------------------------------------------------------------
    /// Synthesizes the C struct on the stack; Vulkan only borrows it for the call.
    [[nodiscard]] constexpr auto AsSubmitInfo() const noexcept -> VkSemaphoreSubmitInfo {
        return {
            .sType       = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
            .pNext       = nullptr,
            .semaphore   = semaphore,
            .value       = value,
            .stageMask   = stage,
            .deviceIndex = 0,
        };
    }

    friend constexpr auto operator==(const SemaphoreSubmit&, const SemaphoreSubmit&) noexcept -> bool = default;
};

static_assert(sizeof(SemaphoreSubmit) == 24, "SemaphoreSubmit must be exactly 24 bytes.");
static_assert(std::is_trivially_copyable_v<SemaphoreSubmit>);

} // namespace ZHLN::Vk
