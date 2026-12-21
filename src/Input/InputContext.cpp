// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "InputContext.hpp"

namespace ZHLN {

void InputContext::BeginFrame() noexcept {
    _devices.BeginFrame();
    _evaluator.BeginFrame();
}

void InputContext::InjectKey(KeyCode key, bool down, PlayerSeat targetSeat) noexcept {
    _devices.InjectKey(key, down, targetSeat);
}

void InputContext::InjectMouseButton(MouseButton button, bool down, PlayerSeat targetSeat) noexcept {
    _devices.InjectMouseButton(button, down, targetSeat);
}

void InputContext::InjectMouseMove(float x, float y, PlayerSeat targetSeat) noexcept {
    _devices.InjectMouseMove(x, y, targetSeat);
}

void InputContext::InjectMouseRelative(float x, float y, float dx, float dy, PlayerSeat targetSeat) noexcept {
    _devices.InjectMouseRelative(x, y, dx, dy, targetSeat);
}

void InputContext::InjectMouseScroll(float delta, PlayerSeat targetSeat) noexcept {
    _devices.InjectMouseScroll(delta, targetSeat);
}

void InputContext::InjectChar(uint32_t codepoint, PlayerSeat targetSeat) noexcept {
    _devices.InjectChar(codepoint, targetSeat);
}

void InputContext::SyncCaptureFlags(bool wantCaptureKeyboard, bool wantCaptureMouse, PlayerSeat seat) noexcept {
    _devices.SyncCaptureFlags(wantCaptureKeyboard, wantCaptureMouse, seat);
}

void InputContext::InjectGamepadConnection(GamepadSlot slot, bool connected, std::string_view name) noexcept {
    if (_devices.IsGamepadConnected(slot) && !connected) {
        _haptics.StopRumble(slot);
    }
    _devices.InjectGamepadConnection(slot, connected, name);
}

void InputContext::InjectGamepadSample(GamepadSlot slot, const GamepadHardwareSample& sample) noexcept {
    _devices.InjectGamepadSample(slot, sample);
}

void InputContext::InjectGamepadButton(GamepadSlot slot, GamepadButton button, bool down) noexcept {
    _devices.InjectGamepadButton(slot, button, down);
}

void InputContext::InjectGamepadAxis(GamepadSlot slot, GamepadAxis axis, float value) noexcept {
    _devices.InjectGamepadAxis(slot, axis, value);
}

void InputContext::DrainHotplugEvents(std::vector<GamepadConnectionEvent>& out) {
    _devices.DrainHotplugEvents(out);
}

void InputContext::RefreshActionsForCurrentFrame() {
    _capture.Update(_devices);
    _evaluator.Evaluate(_actionMaps, _devices);
}

void InputContext::StepHaptics(float dt) noexcept {
    _haptics.Step(dt);
}

void InputContext::EvaluateFrame(float dt) {
    RefreshActionsForCurrentFrame();
    StepHaptics(dt);
}

void InputContext::SetRoutingPolicy(SeatRoutingPolicy policy) noexcept {
    _devices.SetRoutingPolicy(policy);
}

auto InputContext::RoutingPolicy() const noexcept -> SeatRoutingPolicy {
    return _devices.RoutingPolicy();
}

void InputContext::SetKeyboardMouseSeat(PlayerSeat seat, bool enabled) noexcept {
    _devices.SetKeyboardMouseSeat(seat, enabled);
}

auto InputContext::SeatReceivesKeyboardMouse(PlayerSeat seat) const noexcept -> bool {
    return _devices.SeatReceivesKeyboardMouse(seat);
}

auto InputContext::SeatKeyboardMouse(PlayerSeat seat) const noexcept -> const InputState& {
    return _devices.SeatKeyboardMouse(seat);
}

auto InputContext::MutableSeatKeyboardMouse(PlayerSeat seat) noexcept -> Optional<InputState&> {
    return _devices.MutableSeatKeyboardMouse(seat);
}

auto InputContext::ConsumePhysicalInput(PlayerSeat seat) noexcept -> InputState {
    return _devices.ConsumePhysicalInput(seat);
}

auto InputContext::UiCapture(PlayerSeat seat) const noexcept -> UiCaptureState {
    return _devices.UiCapture(seat);
}

auto InputContext::AssignGamepadToSeat(GamepadSlot gamepadSlot, PlayerSeat seat) noexcept -> bool {
    return _devices.AssignGamepadToSeat(gamepadSlot, seat);
}

void InputContext::UnassignGamepad(GamepadSlot gamepadSlot) noexcept {
    _devices.UnassignGamepad(gamepadSlot);
}

auto InputContext::GamepadSeat(GamepadSlot gamepadSlot) const noexcept -> PlayerSeat {
    return _devices.GamepadSeat(gamepadSlot);
}

auto InputContext::ActiveSeat() const noexcept -> PlayerSeat {
    return _devices.ActiveSeat();
}

auto InputContext::Gamepad(GamepadSlot gamepadSlot) const noexcept -> Optional<const GamepadState&> {
    return _devices.Gamepad(gamepadSlot);
}

auto InputContext::MutableGamepad(GamepadSlot gamepadSlot) noexcept -> Optional<GamepadState&> {
    return _devices.MutableGamepad(gamepadSlot);
}

auto InputContext::PrimaryGamepadForSeat(PlayerSeat seat) const noexcept -> Optional<const GamepadState&> {
    return _devices.PrimaryGamepadForSeat(seat);
}

auto InputContext::ConnectedGamepadCount() const noexcept -> size_t {
    return _devices.ConnectedGamepadCount();
}

auto InputContext::LastActiveDevice(PlayerSeat seat) const noexcept -> InputDeviceKind {
    return _devices.LastActiveDevice(seat);
}

void InputContext::SetGamepadDeadzones(
    GamepadSlot gamepadSlot, const DeadzoneConfig& leftStick, const DeadzoneConfig& rightStick, float triggerDz
) noexcept {
    _devices.SetGamepadDeadzones(gamepadSlot, leftStick, rightStick, triggerDz);
}

void InputContext::SetSeatDeadzones(
    PlayerSeat seat, const DeadzoneConfig& leftStick, const DeadzoneConfig& rightStick, float triggerDz
) noexcept {
    _devices.SetSeatDeadzones(seat, leftStick, rightStick, triggerDz);
}

void InputContext::SetRumbleSink(GamepadRumbleSinkFn sink, void* userdata) noexcept {
    _haptics.SetRumbleSink(sink, userdata);
}

auto InputContext::SetGamepadRumble(GamepadSlot gamepadSlot, const GamepadRumble& rumble) noexcept -> bool {
    return _haptics.SetGamepadRumble(gamepadSlot, rumble, _devices.IsGamepadConnected(gamepadSlot));
}

auto InputContext::RumbleSeat(PlayerSeat seat, const GamepadRumble& rumble) noexcept -> uint32_t {
    if (!seat.IsValid()) {
        return 0;
    }
    uint32_t count = 0;
    for (size_t slotIdx = 0; slotIdx < kMaxGamepads; ++slotIdx) {
        const GamepadSlot slot {static_cast<uint8_t>(slotIdx)};
        const auto        gp = _devices.Gamepad(slot);
        if (gp && gp->assignedSeat == seat && _haptics.SetGamepadRumble(slot, rumble, true)) {
            ++count;
        }
    }
    return count;
}

void InputContext::StopRumble(GamepadSlot gamepadSlot) noexcept {
    _haptics.StopRumble(gamepadSlot);
}

void InputContext::StopAllRumble() noexcept {
    _haptics.StopAllRumble();
}

auto InputContext::ActiveRumble(GamepadSlot gamepadSlot) const noexcept -> GamepadRumble {
    return _haptics.ActiveRumble(gamepadSlot);
}

auto InputContext::CreateActionMap(std::string_view name, int32_t priority) -> InputActionMap& {
    return _actionMaps.CreateActionMap(name, priority);
}

auto InputContext::ConfigureActionMap(const ActionMapConfig& config) noexcept -> bool {
    return _actionMaps.ConfigureActionMap(config);
}

auto InputContext::ConfigureActionMap(const ActionMapSpec& spec) noexcept -> bool {
    return _actionMaps.ConfigureActionMap(spec);
}

auto InputContext::ConfigureAction(const ActionConfig& config) noexcept -> ActionID {
    return _actionMaps.ConfigureAction(config);
}

auto InputContext::BindAction(std::string_view mapName, ActionID action, const InputBinding& binding) noexcept -> bool {
    return _actionMaps.BindAction(mapName, action, binding);
}

auto InputContext::RebindAction(std::string_view mapName, ActionID action, size_t slotIndex, const InputBinding& binding) noexcept -> bool {
    return _actionMaps.RebindAction(mapName, action, slotIndex, binding);
}

auto InputContext::ClearActionBindings(std::string_view mapName, ActionID action) noexcept -> bool {
    return _actionMaps.ClearActionBindings(mapName, action);
}

auto InputContext::RemoveActionBinding(std::string_view mapName, ActionID action, size_t slotIndex) noexcept -> bool {
    return _actionMaps.RemoveActionBinding(mapName, action, slotIndex);
}

auto InputContext::HasActionMap(std::string_view mapName) const noexcept -> bool {
    return _actionMaps.HasActionMap(mapName);
}

auto InputContext::IsActionMapEnabled(std::string_view mapName) const noexcept -> bool {
    return _actionMaps.IsActionMapEnabled(mapName);
}

auto InputContext::RemoveActionMap(std::string_view name) -> bool {
    return _actionMaps.RemoveActionMap(name);
}

auto InputContext::FindActionMap(std::string_view name) noexcept -> Optional<InputActionMap&> {
    return _actionMaps.FindActionMap(name);
}

auto InputContext::FindActionMap(std::string_view name) const noexcept -> Optional<const InputActionMap&> {
    return _actionMaps.FindActionMap(name);
}

auto InputContext::ActionMaps() const noexcept -> std::span<const InputActionMap> {
    return _actionMaps.ActionMaps();
}

auto InputContext::SetActionMapEnabled(std::string_view name, bool enabled) noexcept -> bool {
    return _actionMaps.SetActionMapEnabled(name, enabled);
}

auto InputContext::SetActionMapEnabledForSeat(std::string_view name, PlayerSeat seat, bool enabled) noexcept -> bool {
    return _actionMaps.SetActionMapEnabledForSeat(name, seat, enabled);
}

auto InputContext::Action(ActionID id, PlayerSeat seat) const noexcept -> ActionState {
    return _evaluator.Action(id, _devices, seat);
}

auto InputContext::ActionDown(ActionID id, PlayerSeat seat) const noexcept -> bool {
    return Action(id, seat).down;
}

auto InputContext::ActionPressed(ActionID id, PlayerSeat seat) const noexcept -> bool {
    return Action(id, seat).pressed;
}

auto InputContext::ActionHeld(ActionID id, PlayerSeat seat) const noexcept -> bool {
    return Action(id, seat).held;
}

auto InputContext::ActionReleased(ActionID id, PlayerSeat seat) const noexcept -> bool {
    return Action(id, seat).released;
}

auto InputContext::ActionAxis1D(ActionID id, PlayerSeat seat) const noexcept -> float {
    return Action(id, seat).x;
}

auto InputContext::ActionAxis2D(ActionID id, PlayerSeat seat) const noexcept -> Axis2DValue {
    return Action(id, seat).Value2D();
}

auto InputContext::Rebind(std::string_view mapName, std::string_view actionName, size_t slotIndex, const InputBinding& binding) -> bool {
    return _actionMaps.Rebind(mapName, actionName, slotIndex, binding);
}

auto InputContext::AddBinding(std::string_view mapName, std::string_view actionName, const InputBinding& binding) -> bool {
    return _actionMaps.AddBinding(mapName, actionName, binding);
}

auto InputContext::ClearBindings(std::string_view mapName, std::string_view actionName) -> bool {
    return _actionMaps.ClearBindings(mapName, actionName);
}

void InputContext::SnapshotAllDefaults() {
    _actionMaps.SnapshotAllDefaults();
}

auto InputContext::ResetActionMapToDefaults(std::string_view mapName) -> bool {
    return _actionMaps.ResetActionMapToDefaults(mapName);
}

void InputContext::ResetAllToDefaults() {
    _actionMaps.ResetAllToDefaults();
}

auto InputContext::FindConflictingActions(std::string_view mapName, const InputBinding& candidate, std::string_view ignoreAction) const
    -> std::vector<ActionID> {
    return _actionMaps.FindConflictingActions(mapName, candidate, ignoreAction);
}

void InputContext::BeginBindingCapture(PlayerSeat seat, bool captureAxes, KeyCode cancelKey) noexcept {
    _capture.Begin(seat, captureAxes, cancelKey);
}

void InputContext::CancelBindingCapture() noexcept {
    _capture.Cancel();
}

auto InputContext::CaptureStatus() const noexcept -> BindingCaptureStatus {
    return _capture.Status();
}

auto InputContext::TakeCapturedBinding() noexcept -> Optional<InputBinding> {
    return _capture.TakeResult();
}

auto InputContext::SerializeBindings() const -> std::string {
    return ZHLN::SerializeBindings(_actionMaps);
}

auto InputContext::DeserializeBindings(std::string_view text) -> std::expected<void, InputBindingParseError> {
    return ZHLN::DeserializeBindings(text, _actionMaps);
}

} // namespace ZHLN
