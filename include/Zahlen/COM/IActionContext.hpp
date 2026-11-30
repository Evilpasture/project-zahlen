// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/IActionContext.hpp
//
// Input as the COM API sees it: action-map setup, virtual actions and physical
// state out. Configuration descriptors (ActionMapConfig, ActionConfig,
// InputBinding, ActionRebindConfig, InputRoutingConfig) travel via reflected
// ChainInNode lists so future input options extend by chaining
// rather than changing vtable slots.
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
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Input/ActionValues.hpp>
#include <Zahlen/Input/Input.hpp>

#include <cstdint>
#include <expected>
#include <string>
#include <type_traits>

namespace ZHLN::COM {

static_assert(std::is_standard_layout_v<ActionID> && std::is_trivially_copyable_v<ActionID>);
static_assert(std::is_standard_layout_v<ActionState> && std::is_trivially_copyable_v<ActionState>);
static_assert(std::is_standard_layout_v<Axis2DValue> && std::is_trivially_copyable_v<Axis2DValue>);

struct IActionContext : IObject {
    // --- Action-map & binding setup -----------------------------------------

    // Creates or updates an action map. Supported node: ActionMapConfig.
    virtual Result<void> ConfigureActionMap(const ChainInNode* mapChain) noexcept = 0;
    virtual bool                       RemoveActionMap(StringView mapName) noexcept = 0;
    [[nodiscard]] virtual bool         HasActionMap(StringView mapName) const noexcept = 0;
    [[nodiscard]] virtual bool         IsActionMapEnabled(StringView mapName) const noexcept = 0;
    virtual bool                       SetActionMapEnabled(StringView mapName, bool enabled) noexcept = 0;
    virtual bool                       SetActionMapEnabledForSeat(StringView mapName, PlayerSeat seat,
                                                                  bool enabled) noexcept = 0;

    // Creates or updates an action within a map and returns its ActionID.
    // Supported node: ActionConfig.
    virtual Result<ActionID> ConfigureAction(const ChainInNode* actionChain) noexcept = 0;

    // Appends or rebinds a binding on an existing action.
    // Supported nodes: InputBinding (append) or ActionRebindConfig (replace slot).
    virtual Result<void> BindAction(StringView mapName, ActionID action,
                                                  const ChainInNode* bindingChain) noexcept = 0;
    virtual bool                       ClearBindings(StringView mapName, ActionID action) noexcept = 0;

    virtual void SnapshotDefaults() noexcept = 0;
    virtual bool ResetActionMapToDefaults(StringView mapName) noexcept = 0;
    virtual void ResetAllToDefaults() noexcept = 0;

    // Multi-seat routing configuration. Supported node: InputRoutingConfig.
    virtual void                               ConfigureRouting(const ChainInNode* routingChain) noexcept = 0;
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
    [[nodiscard]] virtual Option<InputBinding> TakeCapturedBinding() noexcept = 0;
    [[nodiscard]] virtual BindingCaptureStatus CaptureStatus() const noexcept = 0;

    // Exact serialized UTF-8 bytes (no trailing NUL) returned as a refcounted
    // array view owned by the engine DSO.
    [[nodiscard]] virtual IArrayView<char>* SerializeBindingsRaw() const noexcept = 0;

    [[nodiscard]] auto SerializeBindingsView() const noexcept -> Ref<IArrayView<char>> {
        return AdoptArrayView<char>(SerializeBindingsRaw());
    }

    [[nodiscard]] auto SerializeBindings() const -> std::string {
        return CollectStringView(SerializeBindingsRaw());
    }
    virtual Result<void> DeserializeBindings(StringView text) noexcept = 0;

    // --- Ergonomics & derived reads: not in the vtable ----------------------

    [[nodiscard]] auto TryCreateActionMap(StringView name, int32_t priority = 0, bool enabled = true) noexcept
        -> Result<void> {
        return ConfigureActionMap(InChain(ActionMapConfig {
            .name     = String64(std::string_view(name)),
            .priority = priority,
            .enabled  = enabled,
        }));
    }

    auto CreateActionMap(StringView name, int32_t priority = 0, bool enabled = true) noexcept -> bool {
        return TryCreateActionMap(name, priority, enabled).HasValue();
    }

    [[nodiscard]] auto TryAddAction(StringView mapName, StringView actionName, ActionKind kind = ActionKind::Digital,
                                    Span<const InputBinding> bindings = {}) noexcept -> Result<ActionID> {
        return ConfigureAction(InChain(ActionConfig {
            .mapName         = String64(std::string_view(mapName)),
            .actionName      = String64(std::string_view(actionName)),
            .kind            = kind,
            .replaceBindings = true,
            .bindings        = bindings.data,
            .bindingCount    = static_cast<uint32_t>(bindings.size),
        }));
    }

    auto AddAction(StringView mapName, StringView actionName, ActionKind kind = ActionKind::Digital,
                   Span<const InputBinding> bindings = {}) noexcept -> ActionID {
        return TryAddAction(mapName, actionName, kind, bindings).ValueOr(ActionID {});
    }

    [[nodiscard]] auto TryAddBinding(StringView mapName, ActionID action, const InputBinding& binding) noexcept
        -> Result<void> {
        return BindAction(mapName, action, InChain(binding));
    }

    auto AddBinding(StringView mapName, ActionID action, const InputBinding& binding) noexcept -> bool {
        return TryAddBinding(mapName, action, binding).HasValue();
    }

    [[nodiscard]] auto TryRebind(StringView mapName, ActionID action, uint32_t slotIndex,
                                 const InputBinding& binding) noexcept -> Result<void> {
        return BindAction(mapName, action, InChain(ActionRebindConfig {.slotIndex = slotIndex, .binding = binding}));
    }

    auto Rebind(StringView mapName, ActionID action, uint32_t slotIndex,
                const InputBinding& binding) noexcept -> bool {
        return TryRebind(mapName, action, slotIndex, binding).HasValue();
    }

    void SetRoutingPolicy(SeatRoutingPolicy policy) noexcept {
        InputRoutingConfig current = GetRouting();
        current.policy             = policy;
        ConfigureRouting(InChain(current));
    }

    [[nodiscard]] auto RoutingPolicy() const noexcept -> SeatRoutingPolicy {
        return GetRouting().policy;
    }

    auto SetKeyboardMouseSeat(PlayerSeat seat, bool enabled) noexcept -> bool {
        if (!seat.IsValid()) return false;
        InputRoutingConfig current = GetRouting();
        if (enabled) {
            current.keyboardMouseSeatMask.Set(seat);
        } else {
            current.keyboardMouseSeatMask.Clear(seat);
        }
        ConfigureRouting(InChain(current));
        return true;
    }

    [[nodiscard]] auto ActionDown(ActionID id, PlayerSeat seat = kPrimarySeat) const noexcept -> bool {
        return Action(id, seat).down;
    }

    [[nodiscard]] auto ActionPressed(ActionID id, PlayerSeat seat = kPrimarySeat) const noexcept -> bool {
        return Action(id, seat).pressed;
    }

    [[nodiscard]] auto ActionHeld(ActionID id, PlayerSeat seat = kPrimarySeat) const noexcept -> bool {
        return Action(id, seat).held;
    }

    [[nodiscard]] auto ActionReleased(ActionID id, PlayerSeat seat = kPrimarySeat) const noexcept -> bool {
        return Action(id, seat).released;
    }

    [[nodiscard]] auto ActionAxis1D(ActionID id, PlayerSeat seat = kPrimarySeat) const noexcept -> float {
        return Action(id, seat).x;
    }

    [[nodiscard]] auto ActionAxis2D(ActionID id, PlayerSeat seat = kPrimarySeat) const noexcept -> Axis2DValue {
        return Action(id, seat).Value2D();
    }

protected:
    ~IActionContext() = default;
};

static_assert(AuditInterfaceABI<IActionContext>(), "IActionContext violates the COM ABI rules.");

} // namespace ZHLN::COM
