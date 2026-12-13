// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Read-only action and physical-device queries shared by scheduled systems and
// callers that also have the mutable IActionContext capability.

#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Input/ActionValues.hpp>
#include <Zahlen/Input/Input.hpp>

#include <cstdint>
#include <type_traits>

namespace ZHLN {

struct IActionContext;

// Seat-bound reader returned by IActionReader::ForSeat. Non-owning; valid
// while the originating context lives (same borrowed lifetime as readers).
struct SeatReader {
    SeatReader() noexcept = default;
    SeatReader(const IActionContext* context, PlayerSeat seat) noexcept : _context(context), _seat(seat) {
    }

    [[nodiscard]] ActionState Action(ActionID id) const noexcept;
    [[nodiscard]] bool KeyDown(KeyCode key) const noexcept;
    [[nodiscard]] bool MouseButtonDown(MouseButton button) const noexcept;
    [[nodiscard]] Axis2DValue MouseDelta() const noexcept;
    [[nodiscard]] float MouseWheel() const noexcept;

  private:
    friend struct IActionReader;
    const IActionContext* _context = nullptr;
    PlayerSeat            _seat    = kPrimarySeat;
};

// Non-virtual forwarding view. Its methods compile in the caller's translation
// unit and forward to the IActionContext vtable, so deriving IActionContext from
// this read capability does not add or reorder virtual slots.
struct IActionReader : COM::IObject {
    [[nodiscard]] bool HasActionMap(COM::StringView mapName) const noexcept;
    [[nodiscard]] bool IsActionMapEnabled(COM::StringView mapName) const noexcept;
    [[nodiscard]] InputRoutingConfig GetRouting() const noexcept;

    // Seatless queries are the primary surface. Actions resolve to the
    // active seat -- the seat that most recently produced input, owned by
    // the runtime rather than baked into callers as kPrimarySeat -- and
    // physical keyboard/mouse queries read the OS-fed device state. The
    // runtime cannot guess a seat only when code iterates players itself
    // (local split-screen): use ActionForSeat / ForSeat there.
    [[nodiscard]] ActionState Action(ActionID id) const noexcept;
    [[nodiscard]] ActionState ActionForSeat(ActionID id, PlayerSeat seat) const noexcept;

    [[nodiscard]] bool KeyDown(KeyCode key) const noexcept;
    [[nodiscard]] bool KeyPressed(KeyCode key) const noexcept;
    [[nodiscard]] bool KeyReleased(KeyCode key) const noexcept;
    [[nodiscard]] Axis2DValue MousePosition() const noexcept;
    [[nodiscard]] Axis2DValue MouseDelta() const noexcept;
    [[nodiscard]] float MouseWheel() const noexcept;
    [[nodiscard]] InputDeviceKind LastActiveDevice() const noexcept;

    [[nodiscard]] uint32_t ConnectedGamepadCount() const noexcept;
    [[nodiscard]] bool GamepadConnected(GamepadSlot slot) const noexcept;
    [[nodiscard]] bool GamepadButtonDown(GamepadSlot slot, GamepadButton button) const noexcept;
    [[nodiscard]] float GamepadAxisValue(GamepadSlot slot, GamepadAxis axis) const noexcept;
    [[nodiscard]] PlayerSeat GamepadSeat(GamepadSlot slot) const noexcept;
    [[nodiscard]] bool MouseButtonDown(MouseButton button) const noexcept;
    [[nodiscard]] bool MouseButtonPressed(MouseButton button) const noexcept;
    [[nodiscard]] bool MouseButtonReleased(MouseButton button) const noexcept;
    [[nodiscard]] KeyModifiers Modifiers() const noexcept;
    [[nodiscard]] bool HasModifiers(KeyModifiers required, bool exact) const noexcept;

    // Seat-bound view for player-iterating code (split-screen). Methods
    // mirror the seatless ones but read exactly the given seat.
    [[nodiscard]] auto ForSeat(PlayerSeat seat) const noexcept -> SeatReader;
    [[nodiscard]] bool GamepadButtonPressed(GamepadSlot slot, GamepadButton button) const noexcept;
    [[nodiscard]] bool GamepadButtonReleased(GamepadSlot slot, GamepadButton button) const noexcept;
    [[nodiscard]] StickSample GamepadLeftStick(GamepadSlot slot) const noexcept;
    [[nodiscard]] StickSample GamepadRightStick(GamepadSlot slot) const noexcept;
    [[nodiscard]] float GamepadLeftTrigger(GamepadSlot slot) const noexcept;
    [[nodiscard]] float GamepadRightTrigger(GamepadSlot slot) const noexcept;
    [[nodiscard]] BindingCaptureStatus CaptureStatus() const noexcept;

  protected:
    ~IActionReader() = default;

  private:
    [[nodiscard]] auto Context() const noexcept -> const IActionContext&;
};

static_assert(COM::AuditInterfaceABI<IActionReader>(), "IActionReader violates the COM ABI rules.");

} // namespace ZHLN

namespace ZHLN::COM {

template <>
struct InterfaceContract<ZHLN::IActionReader> {
    [[nodiscard]] static consteval auto Hash() noexcept -> uint64_t {
        return InterfaceContractHash<ZHLN::IActionReader>();
    }
};

} // namespace ZHLN::COM
