// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Where "the device is gone" is decided, in one place, for every renderer.
//
// It names the six enums that carry a DeviceLost member and nothing else, so a
// render TU can ask the question without pulling the renderer subsystems.
//
// GPU build only: the six declarations bring in vulkan/VulkanHeader.hpp and thus
// volk, which the null backend (ZHLN_BUILD_RENDER=OFF) does not have on its
// include path. That build defines no renderer subsystems at all and answers
// the same question with the one code it can produce, FrameResult::DeviceLost.
//
// FrameResult::DeviceLost is accepted alongside the six: once a failure has been
// folded at the frame boundary it is still the same fact, and that is the
// spelling the recovery path holds.

#include <Core/ErrorCode.hpp>
#include <Zahlen/Render/FrameResult.hpp>

#include "Vulkan/Core/ExecutableCommands.hpp"          // CommandRecordingError
#include "Vulkan/Core/RenderCore.hpp"                  // QueueError
#include "Vulkan/Execution/CommandPool.hpp"            // CommandPoolError
#include "Vulkan/Execution/RenderQueue.hpp"            // CommandRingError
#include "Vulkan/Presentation/Swapchain.hpp"           // SwapchainError
#include "Vulkan/Presentation/SwapchainPresenter.hpp"  // PresentationError

namespace ZHLN::Renderer {

[[nodiscard]] inline auto IsDeviceLost(ErrorCode code) noexcept -> bool {
    return code == FrameResult::DeviceLost || code == Vk::QueueError::DeviceLost || code == Vk::CommandPoolError::DeviceLost ||
           code == Vk::CommandRecordingError::DeviceLost || code == Vk::CommandRingError::DeviceLost ||
           code == Vk::SwapchainError::DeviceLost || code == Vk::PresentationError::DeviceLost;
}

/// Fold a subsystem error code at the frame boundary: a device loss becomes
/// the one code recovery acts on, everything else passes through unchanged.
[[nodiscard]] inline auto AsFrameError(ErrorCode code) noexcept -> ErrorCode {
    return IsDeviceLost(code) ? ErrorCode {FrameResult::DeviceLost} : code;
}

} // namespace ZHLN::Renderer
