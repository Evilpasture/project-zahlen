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
#include <Zahlen/COM/IActionReader.hpp>
#include <Zahlen/Input/ActionValues.hpp>
#include <Zahlen/Input/Input.hpp>

#include <cstdint>
#include <string>
#include <type_traits>

namespace ZHLN {

static_assert(std::is_standard_layout_v<ActionID> && std::is_trivially_copyable_v<ActionID>);
static_assert(std::is_standard_layout_v<ActionState> && std::is_trivially_copyable_v<ActionState>);
static_assert(std::is_standard_layout_v<Axis2DValue> && std::is_trivially_copyable_v<Axis2DValue>);

struct IActionContext : IActionReader {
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
    // Seatless Action resolves to the active seat (see IActionReader).
    [[nodiscard]] virtual ActionState Action(ActionID id) const noexcept = 0;
    [[nodiscard]] virtual ActionState ActionForSeat(ActionID id, PlayerSeat seat) const noexcept = 0;

    // --- Physical state -----------------------------------------------------

    [[nodiscard]] virtual bool KeyDown(KeyCode key) const noexcept = 0;
    [[nodiscard]] virtual bool KeyPressed(KeyCode key) const noexcept = 0;
    [[nodiscard]] virtual bool KeyReleased(KeyCode key) const noexcept = 0;

    [[nodiscard]] virtual Axis2DValue MousePosition() const noexcept = 0;
    [[nodiscard]] virtual Axis2DValue MouseDelta() const noexcept = 0;
    [[nodiscard]] virtual float       MouseWheel() const noexcept = 0;

    [[nodiscard]] virtual InputDeviceKind LastActiveDevice() const noexcept = 0;

    // Seat-explicit physical queries, backing IActionReader::ForSeat.
    [[nodiscard]] virtual bool        KeyDownForSeat(KeyCode key, PlayerSeat seat) const noexcept = 0;
    [[nodiscard]] virtual bool        MouseButtonDownForSeat(MouseButton button, PlayerSeat seat) const noexcept = 0;
    [[nodiscard]] virtual Axis2DValue MouseDeltaForSeat(PlayerSeat seat) const noexcept = 0;
    [[nodiscard]] virtual float       MouseWheelForSeat(PlayerSeat seat) const noexcept = 0;

    [[nodiscard]] virtual uint32_t   ConnectedGamepadCount() const noexcept = 0;
    [[nodiscard]] virtual bool       GamepadConnected(GamepadSlot slot) const noexcept = 0;
    [[nodiscard]] virtual bool       GamepadButtonDown(GamepadSlot slot, GamepadButton button) const noexcept = 0;
    [[nodiscard]] virtual float      GamepadAxisValue(GamepadSlot slot, GamepadAxis axis) const noexcept = 0;
    [[nodiscard]] virtual PlayerSeat GamepadSeat(GamepadSlot slot) const noexcept = 0;
    virtual bool                     AssignGamepadToSeat(GamepadSlot slot, PlayerSeat seat) noexcept = 0;

    // Physical-state parity. These read devices even while UI owns capture.
    [[nodiscard]] virtual bool MouseButtonDown(MouseButton button) const noexcept = 0;
    [[nodiscard]] virtual bool MouseButtonPressed(MouseButton button) const noexcept = 0;
    [[nodiscard]] virtual bool MouseButtonReleased(MouseButton button) const noexcept = 0;
    [[nodiscard]] virtual KeyModifiers Modifiers() const noexcept = 0;
    [[nodiscard]] virtual bool HasModifiers(KeyModifiers required, bool exact) const noexcept = 0;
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

inline auto IActionReader::Context() const noexcept -> const IActionContext& {
    return static_cast<const IActionContext&>(*this);
}

inline bool IActionReader::HasActionMap(COM::StringView name) const noexcept { return Context().HasActionMap(name); }
inline bool IActionReader::IsActionMapEnabled(COM::StringView name) const noexcept { return Context().IsActionMapEnabled(name); }
inline InputRoutingConfig IActionReader::GetRouting() const noexcept { return Context().GetRouting(); }
inline ActionState IActionReader::Action(ActionID id) const noexcept { return Context().Action(id); }
inline ActionState IActionReader::ActionForSeat(ActionID id, PlayerSeat seat) const noexcept { return Context().ActionForSeat(id, seat); }
inline bool IActionReader::KeyDown(KeyCode key) const noexcept { return Context().KeyDown(key); }
inline bool IActionReader::KeyPressed(KeyCode key) const noexcept { return Context().KeyPressed(key); }
inline bool IActionReader::KeyReleased(KeyCode key) const noexcept { return Context().KeyReleased(key); }
inline Axis2DValue IActionReader::MousePosition() const noexcept { return Context().MousePosition(); }
inline Axis2DValue IActionReader::MouseDelta() const noexcept { return Context().MouseDelta(); }
inline float IActionReader::MouseWheel() const noexcept { return Context().MouseWheel(); }
inline InputDeviceKind IActionReader::LastActiveDevice() const noexcept { return Context().LastActiveDevice(); }
inline auto IActionReader::ForSeat(PlayerSeat seat) const noexcept -> SeatReader {
    return SeatReader {&Context(), seat};
}
inline ActionState SeatReader::Action(ActionID id) const noexcept { return _context->ActionForSeat(id, _seat); }
inline bool SeatReader::KeyDown(KeyCode key) const noexcept { return _context->KeyDownForSeat(key, _seat); }
inline bool SeatReader::MouseButtonDown(MouseButton button) const noexcept { return _context->MouseButtonDownForSeat(button, _seat); }
inline Axis2DValue SeatReader::MouseDelta() const noexcept { return _context->MouseDeltaForSeat(_seat); }
inline float SeatReader::MouseWheel() const noexcept { return _context->MouseWheelForSeat(_seat); }
inline uint32_t IActionReader::ConnectedGamepadCount() const noexcept { return Context().ConnectedGamepadCount(); }
inline bool IActionReader::GamepadConnected(GamepadSlot slot) const noexcept { return Context().GamepadConnected(slot); }
inline bool IActionReader::GamepadButtonDown(GamepadSlot slot, GamepadButton button) const noexcept { return Context().GamepadButtonDown(slot, button); }
inline float IActionReader::GamepadAxisValue(GamepadSlot slot, GamepadAxis axis) const noexcept { return Context().GamepadAxisValue(slot, axis); }
inline PlayerSeat IActionReader::GamepadSeat(GamepadSlot slot) const noexcept { return Context().GamepadSeat(slot); }
inline bool IActionReader::MouseButtonDown(MouseButton button) const noexcept { return Context().MouseButtonDown(button); }
inline bool IActionReader::MouseButtonPressed(MouseButton button) const noexcept { return Context().MouseButtonPressed(button); }
inline bool IActionReader::MouseButtonReleased(MouseButton button) const noexcept { return Context().MouseButtonReleased(button); }
inline KeyModifiers IActionReader::Modifiers() const noexcept { return Context().Modifiers(); }
inline bool IActionReader::HasModifiers(KeyModifiers required, bool exact) const noexcept { return Context().HasModifiers(required, exact); }
inline bool IActionReader::GamepadButtonPressed(GamepadSlot slot, GamepadButton button) const noexcept { return Context().GamepadButtonPressed(slot, button); }
inline bool IActionReader::GamepadButtonReleased(GamepadSlot slot, GamepadButton button) const noexcept { return Context().GamepadButtonReleased(slot, button); }
inline StickSample IActionReader::GamepadLeftStick(GamepadSlot slot) const noexcept { return Context().GamepadLeftStick(slot); }
inline StickSample IActionReader::GamepadRightStick(GamepadSlot slot) const noexcept { return Context().GamepadRightStick(slot); }
inline float IActionReader::GamepadLeftTrigger(GamepadSlot slot) const noexcept { return Context().GamepadLeftTrigger(slot); }
inline float IActionReader::GamepadRightTrigger(GamepadSlot slot) const noexcept { return Context().GamepadRightTrigger(slot); }
inline BindingCaptureStatus IActionReader::CaptureStatus() const noexcept { return Context().CaptureStatus(); }

static_assert(COM::AuditInterfaceABI<IActionContext>(), "IActionContext violates the COM ABI rules.");

} // namespace ZHLN

namespace ZHLN::COM {

template <>
struct InterfaceContract<IActionContext> {
    [[nodiscard]] static consteval auto Hash() noexcept -> uint64_t {
        return CombinedContractHash<
            IActionContext,
            IActionReader,
            IArrayView<char>>();
    }
};

} // namespace ZHLN::COM
