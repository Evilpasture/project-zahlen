// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// GPU build only (the six enums pull in volk, absent on the null backend,
// which answers with FrameResult::DeviceLost alone). FrameResult::DeviceLost
// is accepted alongside the six: after folding it is the same fact.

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

[[nodiscard]] inline auto AsFrameError(ErrorCode code) noexcept -> ErrorCode {
    return IsDeviceLost(code) ? ErrorCode {FrameResult::DeviceLost} : code;
}

} // namespace ZHLN::Renderer
