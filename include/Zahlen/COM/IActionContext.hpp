// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/IActionContext.hpp
//
// Input as the COM API sees it: action-map setup, virtual actions and physical
// state out. Extensible configuration descriptors (ActionMapConfig,
// ActionConfig, InputRoutingConfig) travel via reflected ChainInNode lists so
// future input options extend by chaining rather than changing vtable slots,
// while fixed-arity operations (AddBinding, RebindAction, BindSeatDevice) take
// direct value parameters.
//
// What is NOT here, and will not be: BeginFrame / RefreshActions /
// EvaluateFrame, and every Inject*. Device events arrive from the PlatformHost
// during IEngine::ProcessEvents(), and evaluation happens inside IEngine::Tick().
// A host that wants input to happen must run the frame, not poke the router --
// otherwise the two entry points race and the order of a frame is a property of
// the host instead of the engine.

#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Core/COM/ArrayView.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Input/ActionValues.hpp>
#include <Zahlen/Input/Input.hpp>

#include <cstdint>
#include <string>
#include <type_traits>

namespace ZHLN {

static_assert(std::is_standard_layout_v<ActionID> && std::is_trivially_copyable_v<ActionID>);
static_assert(std::is_standard_layout_v<ActionState> && std::is_trivially_copyable_v<ActionState>);
static_assert(std::is_standard_layout_v<Axis2DValue> && std::is_trivially_copyable_v<Axis2DValue>);

struct IActionContext : COM::IObject {
    // --- Action-map & binding setup -----------------------------------------

    // Creates or updates an action map. Supported node: ActionMapConfig.
    virtual COM::Result<void> ConfigureActionMap(const COM::ChainInNode* mapChain) noexcept = 0;
    virtual bool                       RemoveActionMap(COM::StringView mapName) noexcept = 0;
    [[nodiscard]] virtual bool         HasActionMap(COM::StringView mapName) const noexcept = 0;
    [[nodiscard]] virtual bool         IsActionMapEnabled(COM::StringView mapName) const noexcept = 0;
    virtual bool                       SetActionMapEnabled(COM::StringView mapName, bool enabled) noexcept = 0;
    virtual bool                       SetActionMapEnabledForSeat(COM::StringView mapName, PlayerSeat seat,
                                                                  bool enabled) noexcept = 0;

    // Creates or updates an action within a map and returns its ActionID.
    // Supported node: ActionConfig.
    virtual COM::Result<ActionID> ConfigureAction(const COM::ChainInNode* actionChain) noexcept = 0;

    // Appends or replaces a binding on an existing action.
    virtual COM::Result<void> AddBinding(COM::StringView mapName, ActionID action, const InputBinding& binding) noexcept = 0;
    virtual COM::Result<void> RebindAction(COM::StringView mapName, ActionID action, uint32_t slotIndex,
                                      const InputBinding& binding) noexcept = 0;
    virtual bool         ClearBindings(COM::StringView mapName, ActionID action) noexcept = 0;

    virtual void SnapshotDefaults() noexcept = 0;
    virtual bool ResetActionMapToDefaults(COM::StringView mapName) noexcept = 0;
    virtual void ResetAllToDefaults() noexcept = 0;

    // Multi-seat routing configuration. Supported node: InputRoutingConfig.
    virtual void                               ConfigureRouting(const COM::ChainInNode* routingChain) noexcept = 0;
    [[nodiscard]] virtual InputRoutingConfig   GetRouting() const noexcept = 0;

    // --- Virtual actions ----------------------------------------------------

    // A zeroed state for an action no enabled map defines, which is the same
    // answer the facade gives: an unbound action is simply not actuated.
    [[nodiscard]] virtual ActionState Action(ActionID id, PlayerSeat seat) const noexcept = 0;

    // --- Physical state -----------------------------------------------------

    [[nodiscard]] virtual bool KeyDown(KeyCode key, PlayerSeat seat) const noexcept = 0;
    [[nodiscard]] virtual bool KeyPressed(KeyCode key, PlayerSeat seat) const noexcept = 0;
    [[nodiscard]] virtual bool KeyReleased(KeyCode key, PlayerSeat seat) const noexcept = 0;

    [[nodiscard]] virtual Axis2DValue MousePosition(PlayerSeat seat) const noexcept = 0;
    [[nodiscard]] virtual Axis2DValue MouseDelta(PlayerSeat seat) const noexcept = 0;
    [[nodiscard]] virtual float       MouseWheel(PlayerSeat seat) const noexcept = 0;

    [[nodiscard]] virtual InputDeviceKind LastActiveDevice(PlayerSeat seat) const noexcept = 0;

    [[nodiscard]] virtual uint32_t   ConnectedGamepadCount() const noexcept = 0;
    [[nodiscard]] virtual bool       GamepadConnected(GamepadSlot slot) const noexcept = 0;
    [[nodiscard]] virtual bool       GamepadButtonDown(GamepadSlot slot, GamepadButton button) const noexcept = 0;
    [[nodiscard]] virtual float      GamepadAxisValue(GamepadSlot slot, GamepadAxis axis) const noexcept = 0;
    [[nodiscard]] virtual PlayerSeat GamepadSeat(GamepadSlot slot) const noexcept = 0;
    virtual bool                     AssignGamepadToSeat(GamepadSlot slot, PlayerSeat seat) noexcept = 0;

    // Physical-state parity. These read devices even while UI owns capture.
    [[nodiscard]] virtual bool MouseButtonDown(MouseButton button, PlayerSeat seat) const noexcept = 0;
    [[nodiscard]] virtual bool MouseButtonPressed(MouseButton button, PlayerSeat seat) const noexcept = 0;
    [[nodiscard]] virtual bool MouseButtonReleased(MouseButton button, PlayerSeat seat) const noexcept = 0;
    [[nodiscard]] virtual KeyModifiers Modifiers(PlayerSeat seat) const noexcept = 0;
    [[nodiscard]] virtual bool HasModifiers(KeyModifiers required, bool exact, PlayerSeat seat) const noexcept = 0;
    [[nodiscard]] virtual bool GamepadButtonPressed(GamepadSlot slot, GamepadButton button) const noexcept = 0;
    [[nodiscard]] virtual bool GamepadButtonReleased(GamepadSlot slot, GamepadButton button) const noexcept = 0;
    [[nodiscard]] virtual StickSample GamepadLeftStick(GamepadSlot slot) const noexcept = 0;
    [[nodiscard]] virtual StickSample GamepadRightStick(GamepadSlot slot) const noexcept = 0;
    [[nodiscard]] virtual float GamepadLeftTrigger(GamepadSlot slot) const noexcept = 0;
    [[nodiscard]] virtual float GamepadRightTrigger(GamepadSlot slot) const noexcept = 0;

    virtual bool SetGamepadRumble(GamepadSlot slot, const GamepadRumble& rumble) noexcept = 0;
    virtual uint32_t RumbleSeat(PlayerSeat seat, const GamepadRumble& rumble) noexcept = 0;
    virtual void StopRumble(GamepadSlot slot) noexcept = 0;
    virtual void StopAllRumble() noexcept = 0;

    virtual void BeginBindingCapture(PlayerSeat seat, bool captureAxes, KeyCode cancelKey) noexcept = 0;
    virtual void CancelBindingCapture() noexcept = 0;
    [[nodiscard]] virtual COM::Option<InputBinding> TakeCapturedBinding() noexcept = 0;
    [[nodiscard]] virtual BindingCaptureStatus CaptureStatus() const noexcept = 0;

    // Exact serialized UTF-8 bytes (no trailing NUL) returned as a refcounted
    // array view owned by the engine DSO.
    [[nodiscard]] virtual COM::IArrayView<char>* ExportBindings() const noexcept = 0;

    [[nodiscard]] auto SerializeBindingsView() const noexcept -> COM::Ref<COM::IArrayView<char>> {
        return COM::AdoptArrayView<char>(ExportBindings());
    }

    [[nodiscard]] auto SerializeBindings() const -> std::string {
        return COM::CollectStringView(ExportBindings());
    }
    virtual COM::Result<void> DeserializeBindings(COM::StringView text) noexcept = 0;

    // --- Inline bridge: compiled in the consumer's TU, never on the wire -----

    [[nodiscard]] auto ConfigureActionMap(const ActionMapConfig& config) noexcept -> COM::Result<void> {
        return ConfigureActionMap(COM::InChain(config));
    }

    [[nodiscard]] auto ConfigureAction(const ActionConfig& config) noexcept -> COM::Result<ActionID> {
        return ConfigureAction(COM::InChain(config));
    }

    void ConfigureRouting(const InputRoutingConfig& config) noexcept {
        ConfigureRouting(COM::InChain(config));
    }

protected:
    ~IActionContext() = default;
};

static_assert(COM::AuditInterfaceABI<IActionContext>(), "IActionContext violates the COM ABI rules.");

} // namespace ZHLN

namespace ZHLN::COM {

template <>
struct InterfaceContract<IActionContext> {
    [[nodiscard]] static consteval auto Hash() noexcept -> uint64_t {
        return CombinedContractHash<
            IActionContext,
            IArrayView<char>>();
    }
};

} // namespace ZHLN::COM
