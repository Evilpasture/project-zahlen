// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include "Vulkan/Core/CommandBuffer.hpp"    // CommandBuffer
#include "Vulkan/Core/Handles.hpp"
#include "Vulkan/Core/Queue.hpp"             // Queue, QueueRef, QueueTags
#include "Vulkan/Core/QueueTag.hpp"          // SubmittableQueueTag
#include "Vulkan/Core/SemaphoreSubmit.hpp"   // SemaphoreSubmit
#include "Vulkan/Execution/CommandRecorder.hpp"
#include <Zahlen/Core/EnumFlags.hpp>
#include <Core/Error.hpp>
#include <array>
#include <cstdint>
#include <span>
#include <type_traits>
#include <utility>

namespace ZHLN::Vk {

// Failures of the semaphore/submission machinery shared by CommandRing and
// FrameSync. Every site that produces one is a wait or a submit whose caller
// asks whether the device is still there.
enum class CommandRingError : uint8_t {
    WaitFailed ZHLN_ANNOTATION(ZHLN::Description<"Waiting on a submission timeline failed"> {}) = 1,
    DeviceLost ZHLN_ANNOTATION(ZHLN::Description<"The graphics device was lost (VK_ERROR_DEVICE_LOST)"> {}),
    QueueFamilyMismatch ZHLN_ANNOTATION(ZHLN::Description<"A staging ring was submitted on a queue of another family"> {}),
};

inline constexpr VkPipelineStageFlags2 kAsyncComputeConsumerStages =
    VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;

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

} // namespace ZHLN::Vk
