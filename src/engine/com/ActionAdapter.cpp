// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "EngineCOM.hpp"

#include <Zahlen/Config.hpp>
#include <Zahlen/Input/ActionValues.hpp>
#include <Zahlen/Log.hpp>
#include <engine/InputContext.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>

namespace ZHLN::COM {

// --------------------------------------------------------- IActionContext
//
// Every override below is written against the same three capability values
// an application gets from Engine::Input()/Haptics(). There is no router
// accessor here and no InputContext include: the COM boundary has exactly
// the surface a host is allowed to use, which is the point of the split.
//
// The router is reached through a mutable Engine because the capabilities
// are constructed by it; the calls themselves are the same value operations
// a caller makes.

void EngineCOM::ConfigureActionMap(const ChainInNode* mapChain) noexcept {
    const auto reportInvalid = [&]([[maybe_unused]] std::string_view detail) noexcept {
        if constexpr (isDev) {
            LogTo<LogSeverity::Warning>(m_logger.Get(), "Engine.Input", "ConfigureActionMap skipped invalid configuration: {}", detail);
        }
    };
    if (mapChain == nullptr) {
        reportInvalid("Null map chain");
        return;
    }

    std::optional<ActionMapConfig> cfg;
    std::optional<ActionMapSpec>   spec;
    const Result<void>             chainRes =
        DispatchInChain<ActionMapConfig, ActionMapSpec>(mapChain, [&](const auto& node) -> Result<void> {
            using NodeT = std::remove_cvref_t<decltype(node)>;
            if constexpr (std::is_same_v<NodeT, ActionMapConfig>) {
                cfg = node;
            } else {
                spec = node;
            }
            return Success;
        });
    if (!chainRes.HasValue()) {
        reportInvalid("Malformed ActionMapConfig/ActionMapSpec chain");
        return;
    }
    if (cfg.has_value() == spec.has_value()) {
        reportInvalid("Chain must provide exactly one of ActionMapConfig or ActionMapSpec");
        return;
    }

    if (spec.has_value()) {
        const std::string_view mapName(spec->map.name);
        if (mapName.empty()) {
            reportInvalid("Empty action map name");
            return;
        }
        if (!Valid(spec->actions)) {
            reportInvalid("Null action span");
            return;
        }
        Inputs().ConfigureActionMap(spec->map);
        for (const ActionDef& action : std::span<const ActionDef>(spec->actions)) {
            const std::string_view actionName(action.name);
            if (actionName.empty()) {
                reportInvalid("Empty action name in ActionMapSpec");
                continue;
            }
            if (!Valid(action.bindings)) {
                reportInvalid("Null binding span in ActionMapSpec");
                continue;
            }
            Inputs().ConfigureAction(action.ToConfig(spec->map.name));
        }
        return;
    }

    const std::string_view mapName(cfg->name);
    if (mapName.empty()) {
        reportInvalid("Empty action map name");
        return;
    }

    Inputs().ConfigureActionMap(*cfg);
}

bool EngineCOM::RemoveActionMap(StringView mapName) noexcept {
    return Inputs().RemoveActionMap(std::string_view(mapName));
}

// HasActionMap / IsActionMapEnabled / GetRouting below are const and answer
// from reads alone, so they take the reader capability instead of asking a
// non-const InputActions for the same answer -- no const_cast, and the
// method says by its callee that it mutates nothing.
bool EngineCOM::HasActionMap(StringView mapName) const noexcept {
    return Reader().HasActionMap(std::string_view(mapName));
}

bool EngineCOM::IsActionMapEnabled(StringView mapName) const noexcept {
    return Reader().IsActionMapEnabled(std::string_view(mapName));
}

bool EngineCOM::SetActionMapEnabled(StringView mapName, bool enabled) noexcept {
    return Inputs().SetActionMapEnabled(std::string_view(mapName), enabled);
}

bool EngineCOM::SetActionMapEnabledForSeat(StringView mapName, PlayerSeat seat, bool enabled) noexcept {
    return Inputs().SetActionMapEnabledForSeat(std::string_view(mapName), seat, enabled);
}

void EngineCOM::ConfigureAction(const ChainInNode* actionChain) noexcept {
    const auto reportInvalid = [&]([[maybe_unused]] std::string_view detail) noexcept {
        if constexpr (isDev) {
            LogTo<LogSeverity::Warning>(m_logger.Get(), "Engine.Input", "ConfigureAction skipped invalid configuration: {}", detail);
        }
    };
    if (actionChain == nullptr) {
        reportInvalid("Null action chain");
        return;
    }

    std::optional<ActionConfig> cfg;
    const Result<void>          chainRes =
        DispatchInChain<ActionConfig>(actionChain, [&](const ActionConfig& inCfg) -> Result<void> {
            cfg = inCfg;
            return Success;
        });
    if (!chainRes.HasValue() || !cfg.has_value()) {
        reportInvalid("Malformed ActionConfig chain");
        return;
    }

    const std::string_view mapName(cfg->mapName);
    const std::string_view actionName(cfg->actionName);
    if (mapName.empty() || actionName.empty()) {
        reportInvalid("Empty map or action name");
        return;
    }
    if (!Valid(cfg->bindings)) {
        reportInvalid("Null binding span");
        return;
    }

    Inputs().ConfigureAction(*cfg);
}

void EngineCOM::AddBinding(StringView mapName, ActionID action, const InputBinding& binding) noexcept {
    const auto reportInvalid = [&]([[maybe_unused]] std::string_view detail) noexcept {
        if constexpr (isDev) {
            LogTo<LogSeverity::Warning>(m_logger.Get(), "Engine.Input", "AddBinding skipped invalid request: {}", detail);
        }
    };
    if (!Valid(mapName) || SafeView(mapName).empty() || !action.Valid()) {
        reportInvalid("Empty map name or invalid ActionID");
        return;
    }
    if (!Inputs().BindAction(SafeView(mapName), action, binding)) {
        reportInvalid("Target map or action does not exist");
    }
}

void EngineCOM::RebindAction(
    StringView mapName, ActionID action, uint32_t slotIndex, const InputBinding& binding) noexcept {
    const auto reportInvalid = [&]([[maybe_unused]] std::string_view detail) noexcept {
        if constexpr (isDev) {
            LogTo<LogSeverity::Warning>(m_logger.Get(), "Engine.Input", "RebindAction skipped invalid request: {}", detail);
        }
    };
    if (!Valid(mapName) || SafeView(mapName).empty() || !action.Valid()) {
        reportInvalid("Empty map name or invalid ActionID");
        return;
    }
    if (!Inputs().RebindAction(SafeView(mapName), action, slotIndex, binding)) {
        reportInvalid("Target map, action, or binding slot does not exist");
    }
}

bool EngineCOM::ClearBindings(StringView mapName, ActionID action) noexcept {
    return Inputs().ClearActionBindings(std::string_view(mapName), action);
}

void EngineCOM::SnapshotDefaults() noexcept {
    Inputs().SnapshotAllDefaults();
}

bool EngineCOM::ResetActionMapToDefaults(StringView mapName) noexcept {
    return Inputs().ResetActionMapToDefaults(std::string_view(mapName));
}

void EngineCOM::ResetAllToDefaults() noexcept {
    Inputs().ResetAllToDefaults();
}

void EngineCOM::ConfigureRouting(const ChainInNode* routingChain) noexcept {
    if (routingChain == nullptr) return;

    std::optional<InputRoutingConfig> cfg;
    const Result<void>                chainRes =
        DispatchInChain<InputRoutingConfig>(routingChain, [&](const InputRoutingConfig& inCfg) -> Result<void> {
            cfg = inCfg;
            return Success;
        });
    if (!chainRes.HasValue() || !cfg.has_value()) return;

    Inputs().SetRoutingPolicy(cfg->policy);
    for (size_t seatIdx = 0; seatIdx < kMaxPlayerSeats; ++seatIdx) {
        const PlayerSeat seat {static_cast<uint8_t>(seatIdx)};
        Inputs().SetKeyboardMouseSeat(seat, cfg->keyboardMouseSeatMask.Contains(seat));
    }
}

InputRoutingConfig EngineCOM::GetRouting() const noexcept {
    SeatMask mask = SeatMask::None();
    for (size_t seatIdx = 0; seatIdx < kMaxPlayerSeats; ++seatIdx) {
        const PlayerSeat seat {static_cast<uint8_t>(seatIdx)};
        if (Reader().SeatReceivesKeyboardMouse(seat)) {
            mask.Set(seat);
        }
    }
    return InputRoutingConfig {
        .policy                = Reader().RoutingPolicy(),
        .keyboardMouseSeatMask = mask,
    };
}

// Seatless Action resolves to the active seat: the runtime owns "who is
// playing", so a solo player on a gamepad assigned to seat 1 still drives
// menus and cameras that never name a seat.
ActionState EngineCOM::Action(ActionID id) const noexcept {
    return Reader().Action(id, Reader().ActiveSeat());
}

ActionState EngineCOM::ActionForSeat(ActionID id, PlayerSeat seat) const noexcept {
    return Reader().Action(id, seat);
}

// The COM contract is deliberately *physical*: a host asking whether a key is
// down is asking about the device, not about who currently owns the keyboard.
// Seatless physical queries therefore read the primary seat, which is where
// the OS feeds keyboard and mouse; ForSeat variants read a named seat.
bool EngineCOM::KeyDown(KeyCode key) const noexcept {
    return Reader().SeatKeyboardMouse(kPrimarySeat).IsKeyDown(key);
}

bool EngineCOM::KeyPressed(KeyCode key) const noexcept {
    return Reader().SeatKeyboardMouse(kPrimarySeat).IsKeyPressed(key);
}

bool EngineCOM::KeyReleased(KeyCode key) const noexcept {
    return Reader().SeatKeyboardMouse(kPrimarySeat).IsKeyReleased(key);
}

Axis2DValue EngineCOM::MousePosition() const noexcept {
    return Axis2DValue {.x = Reader().SeatKeyboardMouse(kPrimarySeat).mouseX, .y = Reader().SeatKeyboardMouse(kPrimarySeat).mouseY};
}

Axis2DValue EngineCOM::MouseDelta() const noexcept {
    return Axis2DValue {.x = Reader().SeatKeyboardMouse(kPrimarySeat).mouseDeltaX, .y = Reader().SeatKeyboardMouse(kPrimarySeat).mouseDeltaY};
}

float EngineCOM::MouseWheel() const noexcept {
    return Reader().SeatKeyboardMouse(kPrimarySeat).mouseWheel;
}

InputDeviceKind EngineCOM::LastActiveDevice() const noexcept {
    return Reader().LastActiveDevice(Reader().ActiveSeat());
}

bool EngineCOM::KeyDownForSeat(KeyCode key, PlayerSeat seat) const noexcept {
    return Reader().SeatKeyboardMouse(seat).IsKeyDown(key);
}

bool EngineCOM::MouseButtonDownForSeat(MouseButton button, PlayerSeat seat) const noexcept {
    return Reader().SeatKeyboardMouse(seat).IsMouseButtonDown(button);
}

Axis2DValue EngineCOM::MouseDeltaForSeat(PlayerSeat seat) const noexcept {
    return Axis2DValue {.x = Reader().SeatKeyboardMouse(seat).mouseDeltaX, .y = Reader().SeatKeyboardMouse(seat).mouseDeltaY};
}

float EngineCOM::MouseWheelForSeat(PlayerSeat seat) const noexcept {
    return Reader().SeatKeyboardMouse(seat).mouseWheel;
}

uint32_t EngineCOM::ConnectedGamepadCount() const noexcept {
    return static_cast<uint32_t>(Reader().ConnectedGamepadCount());
}

bool EngineCOM::GamepadConnected(GamepadSlot slot) const noexcept {
    return (static_cast<bool>(Reader().Gamepad(slot)) && Reader().Gamepad(slot)->connected);
}

bool EngineCOM::GamepadButtonDown(GamepadSlot slot, GamepadButton button) const noexcept {
    return (static_cast<bool>(Reader().Gamepad(slot)) && Reader().Gamepad(slot)->IsButtonDown(button));
}

float EngineCOM::GamepadAxisValue(GamepadSlot slot, GamepadAxis axis) const noexcept {
    return (static_cast<bool>(Reader().Gamepad(slot)) ? Reader().Gamepad(slot)->Axis(axis) : 0.0f);
}

PlayerSeat EngineCOM::GamepadSeat(GamepadSlot slot) const noexcept {
    return Reader().GamepadSeat(slot);
}

bool EngineCOM::AssignGamepadToSeat(GamepadSlot slot, PlayerSeat seat) noexcept {
    return Inputs().AssignGamepadToSeat(slot, seat);
}

bool EngineCOM::MouseButtonDown(MouseButton button) const noexcept { return Reader().SeatKeyboardMouse(kPrimarySeat).IsMouseButtonDown(button); }

bool EngineCOM::MouseButtonPressed(MouseButton button) const noexcept { return Reader().SeatKeyboardMouse(kPrimarySeat).IsMouseButtonPressed(button); }

bool EngineCOM::MouseButtonReleased(MouseButton button) const noexcept { return Reader().SeatKeyboardMouse(kPrimarySeat).IsMouseButtonReleased(button); }

KeyModifiers EngineCOM::Modifiers() const noexcept { return Reader().SeatKeyboardMouse(kPrimarySeat).Modifiers(); }

bool EngineCOM::HasModifiers(KeyModifiers required, bool exact) const noexcept { return Reader().SeatKeyboardMouse(kPrimarySeat).HasModifiers(required, exact); }

bool EngineCOM::GamepadButtonPressed(GamepadSlot slot, GamepadButton button) const noexcept { return (static_cast<bool>(Reader().Gamepad(slot)) && Reader().Gamepad(slot)->IsButtonPressed(button)); }

bool EngineCOM::GamepadButtonReleased(GamepadSlot slot, GamepadButton button) const noexcept { return (static_cast<bool>(Reader().Gamepad(slot)) && Reader().Gamepad(slot)->IsButtonReleased(button)); }

StickSample EngineCOM::GamepadLeftStick(GamepadSlot slot) const noexcept { return (static_cast<bool>(Reader().Gamepad(slot)) ? Reader().Gamepad(slot)->LeftStick() : StickSample {}); }

StickSample EngineCOM::GamepadRightStick(GamepadSlot slot) const noexcept { return (static_cast<bool>(Reader().Gamepad(slot)) ? Reader().Gamepad(slot)->RightStick() : StickSample {}); }

float EngineCOM::GamepadLeftTrigger(GamepadSlot slot) const noexcept { return (static_cast<bool>(Reader().Gamepad(slot)) ? Reader().Gamepad(slot)->LeftTrigger() : 0.0f); }

float EngineCOM::GamepadRightTrigger(GamepadSlot slot) const noexcept { return (static_cast<bool>(Reader().Gamepad(slot)) ? Reader().Gamepad(slot)->RightTrigger() : 0.0f); }

bool EngineCOM::SetGamepadRumble(GamepadSlot slot, const GamepadRumble& rumble) noexcept {
    return Inputs().SetGamepadRumble(slot, rumble);
}

uint32_t EngineCOM::RumbleSeat(PlayerSeat seat, const GamepadRumble& rumble) noexcept {
    return Inputs().RumbleSeat(seat, rumble);
}

void EngineCOM::StopRumble(GamepadSlot slot) noexcept { Inputs().StopRumble(slot); }

void EngineCOM::StopAllRumble() noexcept { Inputs().StopAllRumble(); }

void EngineCOM::BeginBindingCapture(PlayerSeat seat, bool captureAxes, KeyCode cancelKey) noexcept {
    Inputs().BeginBindingCapture(seat, captureAxes, cancelKey);
}

void EngineCOM::CancelBindingCapture() noexcept { Inputs().CancelBindingCapture(); }

Option<InputBinding> EngineCOM::TakeCapturedBinding() noexcept {
    const auto captured = Inputs().TakeCapturedBinding();
    if (!captured) return std::nullopt;
    return *captured;
}

BindingCaptureStatus EngineCOM::CaptureStatus() const noexcept { return Inputs().CaptureStatus(); }

IArrayView<char>* EngineCOM::ExportBindings() const noexcept {
    const auto text = Inputs().SerializeBindings();
    return MakeCharArrayView(text);
}

Result<void, InputBindingParseError> EngineCOM::DeserializeBindings(StringView text) noexcept {
    if (text.data == nullptr && text.size != 0) return InputBindingParseError::InvalidHeader;
    const auto outcome = Inputs().DeserializeBindings(text.size == 0 ? std::string_view {} : std::string_view(text));
    if (!outcome) return outcome.error();
    return Success;
}

} // namespace ZHLN::COM
