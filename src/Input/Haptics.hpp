// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Input/Input.hpp>
#include <array>

namespace ZHLN {

using GamepadRumbleSinkFn = void (*)(void* userdata, GamepadSlot gamepadSlot, const GamepadRumble& rumble) noexcept;

// Per-gamepad rumble timers and platform sink dispatch. Connectivity and seat
// mapping are supplied by the coordinator so Haptics stays decoupled from
// DeviceRouter, ActionMap, and ECS.
class InputHaptics {
  public:
    InputHaptics()  = default;
    ~InputHaptics() = default;

    InputHaptics(const InputHaptics&)                        = delete;
    auto operator=(const InputHaptics&) -> InputHaptics&     = delete;
    InputHaptics(InputHaptics&&) noexcept                    = default;
    auto operator=(InputHaptics&&) noexcept -> InputHaptics& = default;

    void SetRumbleSink(GamepadRumbleSinkFn sink, void* userdata = nullptr) noexcept;
    auto SetGamepadRumble(GamepadSlot gamepadSlot, const GamepadRumble& rumble, bool isConnected = true) noexcept -> bool;
    void StopRumble(GamepadSlot gamepadSlot) noexcept;
    void StopAllRumble() noexcept;
    [[nodiscard]] auto ActiveRumble(GamepadSlot gamepadSlot) const noexcept -> GamepadRumble;
    void Step(float dt) noexcept;

  private:
    struct RumbleChannel {
        GamepadRumble current {};
        float         remainingSeconds = 0.0f;
        bool          active           = false;
    };

    std::array<RumbleChannel, kMaxGamepads> _rumble {};
    GamepadRumbleSinkFn                     _rumbleSink         = nullptr;
    void*                                   _rumbleSinkUserdata = nullptr;
};

} // namespace ZHLN
