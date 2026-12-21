// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Haptics.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace ZHLN {

void InputHaptics::SetRumbleSink(GamepadRumbleSinkFn sink, void* userdata) noexcept {
    _rumbleSink         = sink;
    _rumbleSinkUserdata = userdata;
}

auto InputHaptics::SetGamepadRumble(GamepadSlot gamepadSlot, const GamepadRumble& rumble, bool isConnected) noexcept -> bool {
    if (!gamepadSlot.IsValid() || !isConnected) {
        return false;
    }
    const GamepadRumble sanitized {
        .lowFrequency    = std::clamp(rumble.lowFrequency, 0.0f, 1.0f),
        .highFrequency   = std::clamp(rumble.highFrequency, 0.0f, 1.0f),
        .leftTrigger     = std::clamp(rumble.leftTrigger, 0.0f, 1.0f),
        .rightTrigger    = std::clamp(rumble.rightTrigger, 0.0f, 1.0f),
        .durationSeconds = std::max(0.0f, rumble.durationSeconds),
    };
    if (sanitized.IsZero() || sanitized.durationSeconds <= 0.0f) {
        StopRumble(gamepadSlot);
        return true;
    }

    _rumble[gamepadSlot.Index()] = RumbleChannel {
        .current          = sanitized,
        .remainingSeconds = sanitized.durationSeconds,
        .active           = true,
    };
    if (_rumbleSink != nullptr) {
        _rumbleSink(_rumbleSinkUserdata, gamepadSlot, sanitized);
    }
    return true;
}

void InputHaptics::StopRumble(GamepadSlot gamepadSlot) noexcept {
    if (!gamepadSlot.IsValid()) {
        return;
    }
    const bool wasActive         = _rumble[gamepadSlot.Index()].active;
    _rumble[gamepadSlot.Index()] = RumbleChannel {};
    if (wasActive && _rumbleSink != nullptr) {
        _rumbleSink(_rumbleSinkUserdata, gamepadSlot, GamepadRumble {});
    }
}

void InputHaptics::StopAllRumble() noexcept {
    for (size_t slotIdx = 0; slotIdx < kMaxGamepads; ++slotIdx) {
        StopRumble(GamepadSlot {static_cast<uint8_t>(slotIdx)});
    }
}

auto InputHaptics::ActiveRumble(GamepadSlot gamepadSlot) const noexcept -> GamepadRumble {
    if (!gamepadSlot.IsValid() || !_rumble[gamepadSlot.Index()].active) {
        return GamepadRumble {};
    }
    return _rumble[gamepadSlot.Index()].current;
}

void InputHaptics::Step(float dt) noexcept {
    if (!(dt > 0.0f)) {
        return;
    }
    for (size_t slotIdx = 0; slotIdx < kMaxGamepads; ++slotIdx) {
        const GamepadSlot slot {static_cast<uint8_t>(slotIdx)};
        RumbleChannel&    ch = _rumble[slotIdx];
        if (!ch.active) {
            continue;
        }
        ch.remainingSeconds -= dt;
        if (ch.remainingSeconds <= 0.0f) {
            StopRumble(slot);
        }
    }
}

} // namespace ZHLN
