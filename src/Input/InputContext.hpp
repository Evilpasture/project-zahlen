// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Thin coordinator composing the five input subsystems in src/Input/:
//   * DeviceRouter    -- physical KBM/gamepad state, seat routing, hotplug queue
//   * InputHaptics    -- per-gamepad rumble timers and sink dispatch
//   * ActionMapStore  -- action maps, bindings, defaults, conflict detection
//   * ActionEvaluator -- binding eval, chord specificity, per-seat action edges
//   * BindingCapture  -- interactive key/button/axis capture state machine
// Serialization lives in BindingCodec.{hpp,cpp} as pure free functions.
//
// Engine-private on purpose: nothing here is exported or visible outside the
// engine. Public callers consume values in <Zahlen/Input/Input.hpp> and
// <Zahlen/Input/ActionValues.hpp> through COM::IActionReader / IActionContext
// (see src/Engine/COM/ActionAdapter.cpp and src/Engine/Engine.cpp).

#pragma once

#include <Input/ActionEvaluator.hpp>
#include <Input/ActionMap.hpp>
#include <Input/BindingCapture.hpp>
#include <Input/BindingCodec.hpp>
#include <Input/DeviceRouter.hpp>
#include <Input/Haptics.hpp>
#include <Zahlen/Core/Optional.hpp>
#include <Zahlen/Input/ActionValues.hpp>
#include <Zahlen/Input/Input.hpp>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ZHLN {

class InputContext {
  public:
    InputContext()  = default;
    ~InputContext() = default;

    InputContext(const InputContext&)                        = delete;
    auto operator=(const InputContext&) -> InputContext&     = delete;
    InputContext(InputContext&&) noexcept                    = default;
    auto operator=(InputContext&&) noexcept -> InputContext& = default;

    // --- Subsystem Accessors (const-only to preserve cross-subsystem invariants) ---

    [[nodiscard]] auto Devices() const noexcept -> const DeviceRouter& {
        return _devices;
    }
    [[nodiscard]] auto Haptics() const noexcept -> const InputHaptics& {
        return _haptics;
    }
    [[nodiscard]] auto Store() const noexcept -> const ActionMapStore& {
        return _actionMaps;
    }
    [[nodiscard]] auto Evaluator() const noexcept -> const ActionEvaluator& {
        return _evaluator;
    }
    [[nodiscard]] auto Capture() const noexcept -> const BindingCapture& {
        return _capture;
    }

    // --- Frame Lifecycle & Hardware Device Ingestion -------------------------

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

    void DrainHotplugEvents(std::vector<GamepadConnectionEvent>& out);

    // Updates binding capture and evaluates all enabled action maps in priority
    // order against the previous frame's snapshot. Callers push queued hotplug
    // events onto ECS::EventBus separately via `DrainHotplugEvents`.
    void RefreshActionsForCurrentFrame();
    void StepHaptics(float dt) noexcept;
    void EvaluateFrame(float dt);

    // --- Multi-Seat & Device Routing -----------------------------------------

    void SetRoutingPolicy(SeatRoutingPolicy policy) noexcept;
    [[nodiscard]] auto RoutingPolicy() const noexcept -> SeatRoutingPolicy;

    void SetKeyboardMouseSeat(PlayerSeat seat, bool enabled) noexcept;
    [[nodiscard]] auto SeatReceivesKeyboardMouse(PlayerSeat seat) const noexcept -> bool;

    [[nodiscard]] auto SeatKeyboardMouse(PlayerSeat seat = kPrimarySeat) const noexcept -> const InputState&;
    [[nodiscard]] auto MutableSeatKeyboardMouse(PlayerSeat seat = kPrimarySeat) noexcept -> Optional<InputState&>;
    [[nodiscard]] auto ConsumePhysicalInput(PlayerSeat seat = kPrimarySeat) noexcept -> InputState;
    [[nodiscard]] auto UiCapture(PlayerSeat seat = kPrimarySeat) const noexcept -> UiCaptureState;

    auto AssignGamepadToSeat(GamepadSlot gamepadSlot, PlayerSeat seat) noexcept -> bool;
    void UnassignGamepad(GamepadSlot gamepadSlot) noexcept;
    [[nodiscard]] auto GamepadSeat(GamepadSlot gamepadSlot) const noexcept -> PlayerSeat;

    [[nodiscard]] auto ActiveSeat() const noexcept -> PlayerSeat;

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

    // --- Gamepad Haptics / Rumble --------------------------------------------

    void SetRumbleSink(GamepadRumbleSinkFn sink, void* userdata = nullptr) noexcept;
    auto SetGamepadRumble(GamepadSlot gamepadSlot, const GamepadRumble& rumble) noexcept -> bool;
    auto RumbleSeat(PlayerSeat seat, const GamepadRumble& rumble) noexcept -> uint32_t;
    void StopRumble(GamepadSlot gamepadSlot) noexcept;
    void StopAllRumble() noexcept;
    [[nodiscard]] auto ActiveRumble(GamepadSlot gamepadSlot) const noexcept -> GamepadRumble;

    // --- Action Map Priority Stack -------------------------------------------

    auto CreateActionMap(std::string_view name, int32_t priority = 0) -> InputActionMap&;
    auto ConfigureActionMap(const ActionMapConfig& config) noexcept -> bool;
    auto ConfigureActionMap(const ActionMapSpec& spec) noexcept -> bool;
    auto ConfigureAction(const ActionConfig& config) noexcept -> ActionID;
    auto BindAction(std::string_view mapName, ActionID action, const InputBinding& binding) noexcept -> bool;
    auto RebindAction(std::string_view mapName, ActionID action, size_t slotIndex, const InputBinding& binding) noexcept -> bool;
    auto ClearActionBindings(std::string_view mapName, ActionID action) noexcept -> bool;
    auto RemoveActionBinding(std::string_view mapName, ActionID action, size_t slotIndex) noexcept -> bool;
    [[nodiscard]] auto HasActionMap(std::string_view mapName) const noexcept -> bool;
    [[nodiscard]] auto IsActionMapEnabled(std::string_view mapName) const noexcept -> bool;
    auto RemoveActionMap(std::string_view name) -> bool;
    [[nodiscard]] auto FindActionMap(std::string_view name) noexcept -> Optional<InputActionMap&>;
    [[nodiscard]] auto FindActionMap(std::string_view name) const noexcept -> Optional<const InputActionMap&>;
    [[nodiscard]] auto ActionMaps() const noexcept -> std::span<const InputActionMap>;

    auto SetActionMapEnabled(std::string_view name, bool enabled) noexcept -> bool;
    auto SetActionMapEnabledForSeat(std::string_view name, PlayerSeat seat, bool enabled) noexcept -> bool;

    // --- Virtual Action Queries (Per-Seat) -----------------------------------

    [[nodiscard]] auto Action(ActionID id, PlayerSeat seat = kPrimarySeat) const noexcept -> ActionState;
    [[nodiscard]] auto ActionDown(ActionID id, PlayerSeat seat = kPrimarySeat) const noexcept -> bool;
    [[nodiscard]] auto ActionPressed(ActionID id, PlayerSeat seat = kPrimarySeat) const noexcept -> bool;
    [[nodiscard]] auto ActionHeld(ActionID id, PlayerSeat seat = kPrimarySeat) const noexcept -> bool;
    [[nodiscard]] auto ActionReleased(ActionID id, PlayerSeat seat = kPrimarySeat) const noexcept -> bool;
    [[nodiscard]] auto ActionAxis1D(ActionID id, PlayerSeat seat = kPrimarySeat) const noexcept -> float;
    [[nodiscard]] auto ActionAxis2D(ActionID id, PlayerSeat seat = kPrimarySeat) const noexcept -> Axis2DValue;

    // --- Runtime Rebinding, Conflict Checks, Capture & Serialization ---------

    auto Rebind(std::string_view mapName, std::string_view actionName, size_t slotIndex, const InputBinding& binding) -> bool;
    auto AddBinding(std::string_view mapName, std::string_view actionName, const InputBinding& binding) -> bool;
    auto ClearBindings(std::string_view mapName, std::string_view actionName) -> bool;
    void SnapshotAllDefaults();
    auto ResetActionMapToDefaults(std::string_view mapName) -> bool;
    void ResetAllToDefaults();

    [[nodiscard]] auto
        FindConflictingActions(std::string_view mapName, const InputBinding& candidate, std::string_view ignoreAction = {}) const
        -> std::vector<ActionID>;

    void BeginBindingCapture(PlayerSeat seat = kPrimarySeat, bool captureAxes = false, KeyCode cancelKey = KeyCode::Escape) noexcept;
    void CancelBindingCapture() noexcept;
    [[nodiscard]] auto CaptureStatus() const noexcept -> BindingCaptureStatus;
    [[nodiscard]] auto TakeCapturedBinding() noexcept -> Optional<InputBinding>;

    [[nodiscard]] auto SerializeBindings() const -> std::string;
    [[nodiscard]] auto DeserializeBindings(std::string_view text) -> std::expected<void, InputBindingParseError>;

  private:
    DeviceRouter    _devices {};
    InputHaptics    _haptics {};
    ActionMapStore  _actionMaps {};
    ActionEvaluator _evaluator {};
    BindingCapture  _capture {};
};

} // namespace ZHLN
