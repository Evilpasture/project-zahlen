// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include "Vulkan/Core/Handles.hpp"
#include "Vulkan/Core/QueueError.hpp"  // QueueError
#include "Vulkan/Execution/CommandRecorder.hpp"
#include <Zahlen/Core/EnumFlags.hpp>
#include <Core/Error.hpp>
#include <array>
#include <cstdint>
#include <span>
#include <type_traits>

namespace ZHLN::Vk {

class Context;

// Failures of the semaphore/submission machinery shared by CommandRing and
// FrameSync. Every site that produces one is a wait or a submit whose caller
// asks whether the device is still there.
enum class CommandRingError : uint8_t {
    WaitFailed ZHLN_ANNOTATION(ZHLN::Description<"Waiting on a submission timeline failed"> {}) = 1,
    DeviceLost ZHLN_ANNOTATION(ZHLN::Description<"The graphics device was lost (VK_ERROR_DEVICE_LOST)"> {}),
};

[[nodiscard]] std::expected<void, QueueError> WaitIdle(VkQueue queue) noexcept;

[[nodiscard]] std::expected<void, ErrorCode> SubmitAndWait(
    VkQueue               queue,
    ExecutableCommands    cmd,
    VkSemaphore           waitSemaphore = VK_NULL_HANDLE,
    uint64_t              waitValue     = 0,
    VkPipelineStageFlags2 waitStage     = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT
) noexcept;

inline constexpr VkPipelineStageFlags2 kAsyncComputeConsumerStages =
    VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;

// Compact 24-byte representation of a semaphore synchronization point.
//
// Mirrors the ImageView/GeometryView design: only semantic state is stored and
// the 48-byte VkSemaphoreSubmitInfo (sType/pNext/deviceIndex + padding = 24 dead
// bytes) is synthesized on the stack at the vkQueueSubmit2 boundary.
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

[[nodiscard]] auto
    QueueSubmit(VkQueue queue, ExecutableCommands cmds, std::span<const SemaphoreSubmit> waits = {}, std::span<const SemaphoreSubmit> signals = {}) noexcept
    -> std::expected<void, ErrorCode>;

[[nodiscard]] auto QueueSubmit(
    VkQueue queue,
    ExecutableCommands cmd,
    VkSemaphore waitSemaphore = VK_NULL_HANDLE,
    uint64_t waitValue = 0,
    VkPipelineStageFlags2 waitStage = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
    VkSemaphore signalSemaphore = VK_NULL_HANDLE,
    uint64_t signalValue = 0,
    VkPipelineStageFlags2 signalStage = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT
) noexcept -> std::expected<void, ErrorCode>;

// NOLINTNEXTLINE(performance-enum-size)
enum class BarrierStage : VkPipelineStageFlags2 {
    StageNone                  = 0,
    TopOfPipe                  = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
    BottomOfPipe               = VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT,
    Compute                    = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
    Fragment                   = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
    Vertex                     = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT,
    ColorAttachment            = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
    EarlyFragment              = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT,
    LateFragment               = VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
    Indirect                   = VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT,
    Transfer                   = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
    Copy                       = VK_PIPELINE_STAGE_2_COPY_BIT,
    Clear                      = VK_PIPELINE_STAGE_2_CLEAR_BIT,
    Host                       = VK_PIPELINE_STAGE_2_HOST_BIT,
    AccelerationStructureBuild = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR
};

// NOLINTNEXTLINE(performance-enum-size)
enum class BarrierAccess : VkAccessFlags2 {
    AccessNone    = 0,
    ShaderRead    = VK_ACCESS_2_SHADER_READ_BIT,
    ShaderWrite   = VK_ACCESS_2_SHADER_WRITE_BIT,
    IndirectRead  = VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT,
    TransferRead  = VK_ACCESS_2_TRANSFER_READ_BIT,
    TransferWrite = VK_ACCESS_2_TRANSFER_WRITE_BIT,
    HostRead      = VK_ACCESS_2_HOST_READ_BIT,
    HostWrite     = VK_ACCESS_2_HOST_WRITE_BIT,
    ColorRead     = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT,
    ColorWrite    = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
    DepthRead     = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT,
    DepthWrite    = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,

    AccelerationStructureRead  = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR,
    AccelerationStructureWrite = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR
};

} // namespace ZHLN::Vk

namespace ZHLN {
template <>
inline constexpr bool EnableEnumFlags<Vk::BarrierStage> = true;
template <>
inline constexpr bool EnableEnumFlags<Vk::BarrierAccess> = true;
} // namespace ZHLN

namespace ZHLN::Vk {

using ZHLN::HasAnyFlags;
using ZHLN::HasFlag;
using ZHLN::operator|;
using ZHLN::operator&;
using ZHLN::operator^;
using ZHLN::operator~;
using ZHLN::operator|=;
using ZHLN::operator&=;
using ZHLN::operator^=;

enum class QueueType : uint8_t { Graphics, Compute, Transfer };

template <QueueType QType>
struct CommandBuffer {
    VkCommandBuffer            handle     = VK_NULL_HANDLE;
    static constexpr QueueType queue_type = QType;

                       operator VkCommandBuffer() const noexcept;
    [[nodiscard]] bool Valid() const noexcept;
};

// Defined in RenderQueue.inl, in terms of Context's members, so Context has to be
// complete where the .inl is reached; the .inl includes core/Context.hpp for that.
template <QueueType QType>
[[nodiscard]] constexpr auto ResolveQueue(const Context& ctx) noexcept -> VkQueue;

template <QueueType QType>
[[nodiscard]] constexpr auto ResolveQueueFamily(const Context& ctx) noexcept -> uint32_t;

template <QueueType QType>
[[nodiscard]] inline auto QueueSubmit(
    const Context& ctx,
    ExecutableCommands cmd,
    VkSemaphore waitSemaphore = VK_NULL_HANDLE,
    uint64_t waitValue = 0,
    VkPipelineStageFlags2 waitStage = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
    VkSemaphore signalSemaphore = VK_NULL_HANDLE,
    uint64_t signalValue = 0,
    VkPipelineStageFlags2 signalStage = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT
) noexcept -> std::expected<void, ErrorCode> {
    return QueueSubmit(
        ResolveQueue<QType>(ctx), std::move(cmd), waitSemaphore, waitValue, waitStage, signalSemaphore, signalValue, signalStage
    );
}

}

#include "Vulkan/Execution/RenderQueue.inl"
