// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Execution/FrameSync.hpp"
#include <utility>

namespace ZHLN::Vk {

template <uint32_t N>
    requires(N > 0)
inline FrameSync<N>::~FrameSync() noexcept {
    Reset();
}

template <uint32_t N>
    requires(N > 0)
inline FrameSync<N>::FrameSync(FrameSync&& other) noexcept:
    _device(std::exchange(other._device, VK_NULL_HANDLE)),
    _frames(std::exchange(other._frames, {})),
    _timelineValues(std::exchange(other._timelineValues, {})),
    _computeValuesSubmitted(std::exchange(other._computeValuesSubmitted, {})),
    _graphicsTimelineValues(std::exchange(other._graphicsTimelineValues, {})),
    _graphicsValuesSubmitted(std::exchange(other._graphicsValuesSubmitted, {})) {}

template <uint32_t N>
    requires(N > 0)
inline auto FrameSync<N>::operator=(FrameSync&& other) noexcept -> FrameSync& {
    if (this != &other) {
        Reset();
        _device                 = std::exchange(other._device, VK_NULL_HANDLE);
        _frames                 = std::exchange(other._frames, {});
        _timelineValues         = std::exchange(other._timelineValues, {});
        _computeValuesSubmitted = std::exchange(other._computeValuesSubmitted, {});
        _graphicsTimelineValues = std::exchange(other._graphicsTimelineValues, {});
        _graphicsValuesSubmitted = std::exchange(other._graphicsValuesSubmitted, {});
    }
    return *this;
}

template <uint32_t N>
    requires(N > 0)
inline auto FrameSync<N>::Create(const VkDevice device) noexcept -> std::expected<FrameSync, ErrorCode> {
    if (device == VK_NULL_HANDLE) [[unlikely]] {
        return std::unexpected(FrameSyncError::NullDevice);
    }

    FrameSync sync;
    sync._device = device;

    for (FrameSyncSlot& frame: sync._frames) {
        auto imageAvailable = Semaphore::CreateBinary(device);
        if (!imageAvailable) [[unlikely]] {
            return std::unexpected(imageAvailable.error());
        }
        auto computeTimeline = Semaphore::CreateTimeline(device, 0);
        if (!computeTimeline) [[unlikely]] {
            return std::unexpected(computeTimeline.error());
        }
        auto graphicsTimeline = Semaphore::CreateTimeline(device, 0);
        if (!graphicsTimeline) [[unlikely]] {
            return std::unexpected(graphicsTimeline.error());
        }

        frame.imageAvailable   = std::move(*imageAvailable);
        frame.computeTimeline  = std::move(*computeTimeline);
        frame.graphicsTimeline = std::move(*graphicsTimeline);
    }
    return sync;
}

template <uint32_t N>
    requires(N > 0)
inline void FrameSync<N>::Reset() noexcept {
    _frames                  = {};
    _device                  = VK_NULL_HANDLE;
    _timelineValues          = {};
    _computeValuesSubmitted  = {};
    _graphicsTimelineValues  = {};
    _graphicsValuesSubmitted = {};
}

}
