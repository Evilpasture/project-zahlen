// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "DeviceRouter.hpp"
#include <algorithm>
#include <cmath>

namespace ZHLN {

DeviceRouter::DeviceRouter() {
    for (size_t i = 0; i < kMaxPlayerSeats; ++i) {
        const PlayerSeat seat {static_cast<uint8_t>(i)};
        _seats[i].kbm.seat              = seat;
        _seats[i].receivesKeyboardMouse = (seat == kPrimarySeat);
    }
}

void DeviceRouter::BeginFrame() noexcept {
    for (SeatDeviceState& seat : _seats) {
        seat.kbm.BeginFrame();
    }
    for (GamepadState& gp : _gamepads) {
        gp.BeginFrame();
    }
}

void DeviceRouter::InjectKey(KeyCode key, bool down, PlayerSeat targetSeat) noexcept {
    if (!targetSeat.IsValid() || key == KeyCode::Unknown) {
        return;
    }
    SeatDeviceState& seat = _seats[targetSeat.Index()];
    seat.kbm.SetKey(key, down);
    if (down) {
        seat.kbm.QueueKeyPress(key);
        seat.lastActiveDevice = InputDeviceKind::KeyboardMouse;
        _activeSeat           = targetSeat;
    }
}

void DeviceRouter::InjectMouseButton(MouseButton button, bool down, PlayerSeat targetSeat) noexcept {
    InjectKey(ToKeyCode(button), down, targetSeat);
}

void DeviceRouter::InjectMouseMove(float x, float y, PlayerSeat targetSeat) noexcept {
    if (!targetSeat.IsValid()) {
        return;
    }
    SeatDeviceState& seat   = _seats[targetSeat.Index()];
    const float      before = std::abs(seat.kbm.mouseDeltaX) + std::abs(seat.kbm.mouseDeltaY);
    seat.kbm.ApplyLocalMotion(x, y);
    const float after = std::abs(seat.kbm.mouseDeltaX) + std::abs(seat.kbm.mouseDeltaY);
    if (after > before + 0.5f) {
        seat.lastActiveDevice = InputDeviceKind::KeyboardMouse;
    }
}

void DeviceRouter::InjectMouseRelative(float x, float y, float dx, float dy, PlayerSeat targetSeat) noexcept {
    if (!targetSeat.IsValid()) {
        return;
    }
    SeatDeviceState& seat   = _seats[targetSeat.Index()];
    const float      before = std::abs(seat.kbm.mouseDeltaX) + std::abs(seat.kbm.mouseDeltaY);
    seat.kbm.ApplyRelativeMotion(x, y, dx, dy);
    const float after = std::abs(seat.kbm.mouseDeltaX) + std::abs(seat.kbm.mouseDeltaY);
    if (after > before + 0.5f) {
        seat.lastActiveDevice = InputDeviceKind::KeyboardMouse;
    }
}

void DeviceRouter::InjectMouseScroll(float delta, PlayerSeat targetSeat) noexcept {
    if (!targetSeat.IsValid()) {
        return;
    }
    SeatDeviceState& seat = _seats[targetSeat.Index()];
    seat.kbm.ApplyWheel(delta);
    if (std::abs(delta) > 1e-4f) {
        seat.lastActiveDevice = InputDeviceKind::KeyboardMouse;
    }
}

void DeviceRouter::InjectChar(uint32_t codepoint, PlayerSeat targetSeat) noexcept {
    if (!targetSeat.IsValid()) {
        return;
    }
    _seats[targetSeat.Index()].kbm.QueueChar(codepoint);
}

void DeviceRouter::SyncCaptureFlags(bool wantCaptureKeyboard, bool wantCaptureMouse, PlayerSeat seat) noexcept {
    if (!seat.IsValid()) {
        return;
    }
    _seats[seat.Index()].uiCapture = UiCaptureState {.keyboard = wantCaptureKeyboard, .mouse = wantCaptureMouse};
}

auto DeviceRouter::UiCapture(PlayerSeat seat) const noexcept -> UiCaptureState {
    return seat.IsValid() ? _seats[seat.Index()].uiCapture : UiCaptureState {};
}

auto DeviceRouter::SelectAutoSeatForGamepad(GamepadSlot slot) const noexcept -> PlayerSeat {
    if (_routingPolicy == SeatRoutingPolicy::SharePrimarySeat) {
        return (slot.IsValid() && slot.Index() < kMaxPlayerSeats)
                   ? PlayerSeat {static_cast<uint8_t>(slot.Index())}
                   : PlayerSeat {};
    }

    // DedicatedGamepadSeats: prefer seats that do NOT already have KB/M or another connected gamepad.
    for (size_t si = 0; si < kMaxPlayerSeats; ++si) {
        const PlayerSeat s {static_cast<uint8_t>(si)};
        if (_seats[si].receivesKeyboardMouse) {
            continue;
        }
        bool occupied = false;
        for (size_t g = 0; g < kMaxGamepads; ++g) {
            if (GamepadSlot {static_cast<uint8_t>(g)} != slot && _gamepads[g].connected && _gamepads[g].assignedSeat == s) {
                occupied = true;
                break;
            }
        }
        if (!occupied) {
            return s;
        }
    }

    // Fallback: any seat without a connected gamepad.
    for (size_t si = 0; si < kMaxPlayerSeats; ++si) {
        const PlayerSeat s {static_cast<uint8_t>(si)};
        bool             occupied = false;
        for (size_t g = 0; g < kMaxGamepads; ++g) {
            if (GamepadSlot {static_cast<uint8_t>(g)} != slot && _gamepads[g].connected && _gamepads[g].assignedSeat == s) {
                occupied = true;
                break;
            }
        }
        if (!occupied) {
            return s;
        }
    }
    return {};
}

void DeviceRouter::InjectGamepadConnection(GamepadSlot slot, bool connected, std::string_view name) noexcept {
    if (!slot.IsValid()) {
        return;
    }
    GamepadState& gp = _gamepads[slot.Index()];
    if (gp.connected == connected) {
        if (connected && !name.empty()) {
            gp.name.assign(name);
        }
        return;
    }

    if (connected) {
        gp.connected = true;
        gp.name.assign(name.empty() ? std::string_view("Gamepad") : name);
        gp.ResetTransientState();
        if (!gp.assignedSeat.IsValid()) {
            gp.assignedSeat = SelectAutoSeatForGamepad(slot);
        }
        if (gp.assignedSeat.IsValid()) {
            _seats[gp.assignedSeat.Index()].lastActiveDevice = InputDeviceKind::Gamepad;
        }
    } else {
        const PlayerSeat prevSeat = gp.assignedSeat;
        gp.connected              = false;
        gp.ResetTransientState();
        gp.assignedSeat = {};
        _pendingHotplugEvents.push_back(GamepadConnectionEvent {
            .gamepadSlot  = slot,
            .assignedSeat = prevSeat,
            .connected    = false,
            .name         = gp.name,
        });
        return;
    }

    _pendingHotplugEvents.push_back(GamepadConnectionEvent {
        .gamepadSlot  = slot,
        .assignedSeat = gp.assignedSeat,
        .connected    = true,
        .name         = gp.name,
    });
}

void DeviceRouter::InjectGamepadSample(GamepadSlot slot, const GamepadHardwareSample& sample) noexcept {
    if (!slot.IsValid()) {
        return;
    }
    GamepadState& gp = _gamepads[slot.Index()];
    if (!gp.connected) {
        InjectGamepadConnection(slot, true, "Gamepad");
    }
    gp.ApplySample(sample);
    if (gp.assignedSeat.IsValid() && gp.HasAnyActivity()) {
        _seats[gp.assignedSeat.Index()].lastActiveDevice = InputDeviceKind::Gamepad;
        _activeSeat                                      = gp.assignedSeat;
    }
}

void DeviceRouter::InjectGamepadButton(GamepadSlot slot, GamepadButton button, bool down) noexcept {
    if (!slot.IsValid()) {
        return;
    }
    GamepadState& gp = _gamepads[slot.Index()];
    if (!gp.connected) {
        return;
    }
    gp.SetButton(button, down);
    if (down && gp.assignedSeat.IsValid()) {
        _seats[gp.assignedSeat.Index()].lastActiveDevice = InputDeviceKind::Gamepad;
        _activeSeat                                      = gp.assignedSeat;
    }
}

void DeviceRouter::InjectGamepadAxis(GamepadSlot slot, GamepadAxis axis, float value) noexcept {
    if (!slot.IsValid()) {
        return;
    }
    GamepadState& gp = _gamepads[slot.Index()];
    if (!gp.connected) {
        return;
    }
    gp.SetAxis(axis, value);
    if (gp.assignedSeat.IsValid() && std::abs(gp.Axis(axis)) > 0.05f) {
        _seats[gp.assignedSeat.Index()].lastActiveDevice = InputDeviceKind::Gamepad;
    }
}

void DeviceRouter::DrainHotplugEvents(std::vector<GamepadConnectionEvent>& out) {
    if (_pendingHotplugEvents.empty()) {
        return;
    }
    out.insert(out.end(), _pendingHotplugEvents.begin(), _pendingHotplugEvents.end());
    _pendingHotplugEvents.clear();
}

void DeviceRouter::SetRoutingPolicy(SeatRoutingPolicy policy) noexcept {
    _routingPolicy = policy;
}

void DeviceRouter::SetKeyboardMouseSeat(PlayerSeat seat, bool enabled) noexcept {
    if (!seat.IsValid()) {
        return;
    }
    _seats[seat.Index()].receivesKeyboardMouse = enabled;
}

auto DeviceRouter::SeatReceivesKeyboardMouse(PlayerSeat seat) const noexcept -> bool {
    return seat.IsValid() && _seats[seat.Index()].receivesKeyboardMouse;
}

auto DeviceRouter::SeatKeyboardMouse(PlayerSeat seat) const noexcept -> const InputState& {
    if (seat.IsValid()) {
        return _seats[seat.Index()].kbm;
    }
    static const InputState kEmpty {};
    return kEmpty;
}

auto DeviceRouter::MutableSeatKeyboardMouse(PlayerSeat seat) noexcept -> Optional<InputState&> {
    if (!seat.IsValid()) {
        return {};
    }
    return _seats[seat.Index()].kbm;
}

auto DeviceRouter::ConsumePhysicalInput(PlayerSeat seat) noexcept -> InputState {
    auto state = MutableSeatKeyboardMouse(seat);
    if (!state) {
        return InputState {};
    }
    auto snapshot = *state;
    state->ClearQueuedInput();
    return snapshot;
}

auto DeviceRouter::AssignGamepadToSeat(GamepadSlot gamepadSlot, PlayerSeat seat) noexcept -> bool {
    if (!gamepadSlot.IsValid() || (!seat.IsValid() && seat.value != 0)) {
        return false;
    }
    _gamepads[gamepadSlot.Index()].assignedSeat = seat;
    return true;
}

void DeviceRouter::UnassignGamepad(GamepadSlot gamepadSlot) noexcept {
    if (gamepadSlot.IsValid()) {
        _gamepads[gamepadSlot.Index()].assignedSeat = {};
    }
}

auto DeviceRouter::GamepadSeat(GamepadSlot gamepadSlot) const noexcept -> PlayerSeat {
    return gamepadSlot.IsValid() ? _gamepads[gamepadSlot.Index()].assignedSeat : PlayerSeat {};
}

auto DeviceRouter::IsGamepadConnected(GamepadSlot gamepadSlot) const noexcept -> bool {
    return gamepadSlot.IsValid() && _gamepads[gamepadSlot.Index()].connected;
}

auto DeviceRouter::Gamepad(GamepadSlot gamepadSlot) const noexcept -> Optional<const GamepadState&> {
    if (!gamepadSlot.IsValid() || !_gamepads[gamepadSlot.Index()].connected) {
        return {};
    }
    return _gamepads[gamepadSlot.Index()];
}

auto DeviceRouter::MutableGamepad(GamepadSlot gamepadSlot) noexcept -> Optional<GamepadState&> {
    if (!gamepadSlot.IsValid()) {
        return {};
    }
    return _gamepads[gamepadSlot.Index()];
}

auto DeviceRouter::PrimaryGamepadForSeat(PlayerSeat seat) const noexcept -> Optional<const GamepadState&> {
    if (!seat.IsValid()) {
        return {};
    }
    for (size_t g = 0; g < kMaxGamepads; ++g) {
        if (_gamepads[g].connected && _gamepads[g].assignedSeat == seat) {
            return _gamepads[g];
        }
    }
    return {};
}

auto DeviceRouter::ConnectedGamepadCount() const noexcept -> size_t {
    size_t count = 0;
    for (const GamepadState& gp : _gamepads) {
        if (gp.connected) {
            ++count;
        }
    }
    return count;
}

auto DeviceRouter::LastActiveDevice(PlayerSeat seat) const noexcept -> InputDeviceKind {
    return seat.IsValid() ? _seats[seat.Index()].lastActiveDevice : InputDeviceKind::KeyboardMouse;
}

void DeviceRouter::SetGamepadDeadzones(
    GamepadSlot gamepadSlot, const DeadzoneConfig& leftStick, const DeadzoneConfig& rightStick, float triggerDz
) noexcept {
    if (!gamepadSlot.IsValid()) {
        return;
    }
    _gamepads[gamepadSlot.Index()].leftStickDeadzone  = leftStick;
    _gamepads[gamepadSlot.Index()].rightStickDeadzone = rightStick;
    _gamepads[gamepadSlot.Index()].triggerDeadzone    = std::clamp(triggerDz, 0.0f, 0.95f);
}

void DeviceRouter::SetSeatDeadzones(
    PlayerSeat seat, const DeadzoneConfig& leftStick, const DeadzoneConfig& rightStick, float triggerDz
) noexcept {
    for (size_t slotIdx = 0; slotIdx < kMaxGamepads; ++slotIdx) {
        if (_gamepads[slotIdx].assignedSeat == seat) {
            SetGamepadDeadzones(GamepadSlot {static_cast<uint8_t>(slotIdx)}, leftStick, rightStick, triggerDz);
        }
    }
}

} // namespace ZHLN
