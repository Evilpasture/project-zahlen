// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Everything vkDeviceWaitIdle, vkQueueWaitIdle and vkQueueSubmit2 can report,
// and nothing else: the spec closes the set for those three calls, so a caller
// can branch on the whole domain. Returning this instead of ErrorCode keeps
// pipeline, swapchain and allocation failures out of the signature, and the
// render layer still asks DeviceLost from the one place it asks every domain
// (IsDeviceLost in src/Render/DeviceLoss.hpp).
//
// Lives in its own header because both halves of the wait/submit surface need
// it: RenderCore.hpp declares the device idle wait and RenderQueue.hpp the queue
// one, and RenderCore.hpp already reaches RenderQueue.hpp through
// Execution/Barriers.hpp, so either header including the other would close a
// cycle.

// Format a QueueError as ErrorCode(code), not bare. Zahlen/Log.hpp does not
// include the enum formatter, so passing the enum straight to a log line only
// compiles where Reflection/EnumFormat.hpp happens to arrive transitively, and
// the error it prints that way is the enumerator without its description.

#include "Vulkan/Header.hpp"

#include <Zahlen/Core/Description.hpp>
#include <cstdint>

namespace ZHLN::Vk {

enum class QueueError : uint8_t {
    DeviceLost ZHLN_ANNOTATION(ZHLN::Description<"The graphics device was lost (VK_ERROR_DEVICE_LOST)"> {}) = 1,
    OutOfDeviceMemory ZHLN_ANNOTATION(ZHLN::Description<"The device ran out of memory it owns (VK_ERROR_OUT_OF_DEVICE_MEMORY)"> {}),
    OutOfHostMemory ZHLN_ANNOTATION(ZHLN::Description<"The process ran out of host memory (VK_ERROR_OUT_OF_HOST_MEMORY)"> {}),
    ValidationFailed ZHLN_ANNOTATION(ZHLN::Description<"A validation layer rejected the call (VK_ERROR_VALIDATION_FAILED)"> {}),
    // VK_ERROR_UNKNOWN, and any other negative code. A driver that returns one
    // of these has no meaning to hand over, so this member carries none.
    Unknown ZHLN_ANNOTATION(ZHLN::Description<"The driver returned a result code with no domain meaning"> {}),
};

// Callers pass a failing result; VK_SUCCESS has no QueueError. Every site that
// maps one of the three results goes through here so they agree.
[[nodiscard]] constexpr auto MapQueueResult(VkResult result) noexcept -> QueueError {
    switch (result) {
        case VK_ERROR_DEVICE_LOST:
            return QueueError::DeviceLost;
        case VK_ERROR_OUT_OF_DEVICE_MEMORY:
            return QueueError::OutOfDeviceMemory;
        case VK_ERROR_OUT_OF_HOST_MEMORY:
            return QueueError::OutOfHostMemory;
        case VK_ERROR_VALIDATION_FAILED:
            return QueueError::ValidationFailed;
        default:
            return QueueError::Unknown;
    }
}

} // namespace ZHLN::Vk
