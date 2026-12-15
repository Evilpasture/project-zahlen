// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Read-only virtual-action queries shared by scheduled systems and callers
// that also hold the mutable IActionContext capability. Physical keyboard,
// mouse, and gamepad queries live on IActionContext and
// IWindowHost::ReadHostInput so scheduled systems go through Action(...).

#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Input/ActionValues.hpp>
#include <Zahlen/Input/Input.hpp>

#include <cstdint>
#include <string_view>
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

    template <typename T>
    [[nodiscard]] auto Read(std::string_view mapName) const noexcept -> T;

    template <typename T>
        requires TemplatedDetail::HasStaticActionMapName<T>
    [[nodiscard]] auto Read() const noexcept -> T;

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
    // the runtime rather than baked into callers as kPrimarySeat. When code
    // iterates players itself (local split-screen), use ActionForSeat /
    // ForSeat instead.
    [[nodiscard]] ActionState Action(ActionID id) const noexcept;
    [[nodiscard]] ActionState ActionForSeat(ActionID id, PlayerSeat seat) const noexcept;
    [[nodiscard]] InputDeviceKind LastActiveDevice() const noexcept;

    // Reflects a plain aggregate struct of ActionState / bool / float / Axis2DValue
    // fields and reads each "<map>.<snake_case_field>" action in one call.
    template <typename T>
    [[nodiscard]] auto Read(std::string_view mapName) const noexcept -> T;

    template <typename T>
        requires TemplatedDetail::HasStaticActionMapName<T>
    [[nodiscard]] auto Read() const noexcept -> T;

    // Seat-bound view for player-iterating code (split-screen).
    [[nodiscard]] auto ForSeat(PlayerSeat seat) const noexcept -> SeatReader;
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
