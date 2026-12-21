// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Core/Optional.hpp>
#include <Zahlen/Input/Input.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace ZHLN {

// Physical keyboard/mouse and gamepad state, multi-seat routing, UI capture
// flags, and queued hotplug notifications. Owns no action maps, haptics, or ECS
// dependencies; callers drain hotplug events into their event bus.
class DeviceRouter {
  public:
    DeviceRouter();
    ~DeviceRouter() = default;

    DeviceRouter(const DeviceRouter&)                        = delete;
    auto operator=(const DeviceRouter&) -> DeviceRouter&     = delete;
    DeviceRouter(DeviceRouter&&) noexcept                    = default;
    auto operator=(DeviceRouter&&) noexcept -> DeviceRouter& = default;

    void BeginFrame() noexcept;

    void InjectKey(KeyCode key, bool down, PlayerSeat targetSeat = kPrimarySeat) noexcept;
    void InjectMouseButton(MouseButton button, bool down, PlayerSeat targetSeat = kPrimarySeat) noexcept;
    void InjectMouseMove(float x, float y, PlayerSeat targetSeat = kPrimarySeat) noexcept;
    void InjectMouseRelative(float x, float y, float dx, float dy, PlayerSeat targetSeat = kPrimarySeat) noexcept;
    void InjectMouseScroll(float delta, PlayerSeat targetSeat = kPrimarySeat) noexcept;
    void InjectChar(uint32_t codepoint, PlayerSeat targetSeat = kPrimarySeat) noexcept;
    void SyncCaptureFlags(bool wantCaptureKeyboard, bool wantCaptureMouse, PlayerSeat seat = kPrimarySeat) noexcept;

    void InjectGamepadConnection(GamepadSlot slot, bool connected, std::string_view name = {}) noexcept;
    void InjectGamepadSample(GamepadSlot slot, const GamepadHardwareSample& sample) noexcept;
    void InjectGamepadButton(GamepadSlot slot, GamepadButton button, bool down) noexcept;
    void InjectGamepadAxis(GamepadSlot slot, GamepadAxis axis, float value) noexcept;

    // Appends queued hotplug events to `out` and clears the internal queue.
    // Returns without allocating when no hotplug events are pending.
    void DrainHotplugEvents(std::vector<GamepadConnectionEvent>& out);
    [[nodiscard]] auto PendingHotplugEvents() const noexcept -> std::span<const GamepadConnectionEvent> {
        return _pendingHotplugEvents;
    }
    void ClearHotplugEvents() noexcept {
        _pendingHotplugEvents.clear();
    }

    void SetRoutingPolicy(SeatRoutingPolicy policy) noexcept;
    [[nodiscard]] auto RoutingPolicy() const noexcept -> SeatRoutingPolicy {
        return _routingPolicy;
    }

    void SetKeyboardMouseSeat(PlayerSeat seat, bool enabled) noexcept;
    [[nodiscard]] auto SeatReceivesKeyboardMouse(PlayerSeat seat) const noexcept -> bool;

    [[nodiscard]] auto SeatKeyboardMouse(PlayerSeat seat = kPrimarySeat) const noexcept -> const InputState&;
    [[nodiscard]] auto MutableSeatKeyboardMouse(PlayerSeat seat = kPrimarySeat) noexcept -> Optional<InputState&>;
    [[nodiscard]] auto ConsumePhysicalInput(PlayerSeat seat = kPrimarySeat) noexcept -> InputState;
    [[nodiscard]] auto UiCapture(PlayerSeat seat = kPrimarySeat) const noexcept -> UiCaptureState;

    auto AssignGamepadToSeat(GamepadSlot gamepadSlot, PlayerSeat seat) noexcept -> bool;
    void UnassignGamepad(GamepadSlot gamepadSlot) noexcept;
    [[nodiscard]] auto GamepadSeat(GamepadSlot gamepadSlot) const noexcept -> PlayerSeat;

    [[nodiscard]] auto ActiveSeat() const noexcept -> PlayerSeat {
        return _activeSeat;
    }

    [[nodiscard]] auto IsGamepadConnected(GamepadSlot gamepadSlot) const noexcept -> bool;
    [[nodiscard]] auto Gamepad(GamepadSlot gamepadSlot) const noexcept -> Optional<const GamepadState&>;
    [[nodiscard]] auto MutableGamepad(GamepadSlot gamepadSlot) noexcept -> Optional<GamepadState&>;
    [[nodiscard]] auto PrimaryGamepadForSeat(PlayerSeat seat = kPrimarySeat) const noexcept -> Optional<const GamepadState&>;
    [[nodiscard]] auto ConnectedGamepadCount() const noexcept -> size_t;

    [[nodiscard]] auto LastActiveDevice(PlayerSeat seat = kPrimarySeat) const noexcept -> InputDeviceKind;

    void SetGamepadDeadzones(
        GamepadSlot gamepadSlot, const DeadzoneConfig& leftStick, const DeadzoneConfig& rightStick, float triggerDz = 0.05f
    ) noexcept;
    void SetSeatDeadzones(
        PlayerSeat seat, const DeadzoneConfig& leftStick, const DeadzoneConfig& rightStick, float triggerDz = 0.05f
    ) noexcept;

  private:
    struct SeatDeviceState {
        InputState      kbm {};
        UiCaptureState  uiCapture {};
        bool            receivesKeyboardMouse = false;
        InputDeviceKind lastActiveDevice      = InputDeviceKind::KeyboardMouse;
    };

    [[nodiscard]] auto SelectAutoSeatForGamepad(GamepadSlot slot) const noexcept -> PlayerSeat;

    SeatRoutingPolicy                        _routingPolicy = SeatRoutingPolicy::SharePrimarySeat;
    PlayerSeat                               _activeSeat    = kPrimarySeat;
    std::array<SeatDeviceState, kMaxPlayerSeats> _seats {};
    std::array<GamepadState, kMaxGamepads>   _gamepads {};
    std::vector<GamepadConnectionEvent>      _pendingHotplugEvents;
};

} // namespace ZHLN
