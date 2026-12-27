// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Read-only virtual-action queries shared by scheduled systems and callers
// that also hold the mutable IActionContext capability. Physical keyboard,
// mouse, and gamepad queries live on IActionContext and
// IWindowHost::ReadHostInput so scheduled systems go through Action(...).

#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Input/ActionValues.hpp>
#include <Zahlen/Input/Input.hpp>

#include <cstdint>
#include <string_view>
#include <type_traits>

namespace ZHLN {

struct IActionReader;

// Seat-bound reader returned by IActionReader::ForSeat. Non-owning; valid
// while the originating reader lives (same borrowed lifetime as readers).
struct SeatReader {
    SeatReader() noexcept = default;
    SeatReader(const IActionReader* reader, PlayerSeat seat) noexcept : _reader(reader), _seat(seat) {
    }

    [[nodiscard]] ActionState Action(ActionID id) const noexcept;

    template <typename T>
    [[nodiscard]] auto Read(std::string_view mapName) const noexcept -> T;

    template <typename T>
        requires TemplatedDetail::HasStaticActionMapName<T>
    [[nodiscard]] auto Read() const noexcept -> T;

  private:
    friend struct IActionReader;
    const IActionReader* _reader = nullptr;
    PlayerSeat           _seat   = kPrimarySeat;
};

// The read side of input, and the whole of what a scheduled system is handed.
// These are its own virtuals, so any object that answers them is a valid
// IActionReader: the engine's action context, or a host's own reader. A host
// without input, such as a headless ILogicWorld, lends no IActionReader at all,
// and a system that takes ActionReader is refused when it is registered there.
// This interface used to forward by casting *this to IActionContext, which is
// undefined behaviour for every IActionReader that was not really an
// IActionContext. That cast is gone, and IActionContext now derives from this
// interface and overrides these slots once rather than declaring a parallel set.
struct IActionReader : COM::IObject {
    [[nodiscard]] virtual bool                HasActionMap(COM::StringView mapName) const noexcept      = 0;
    [[nodiscard]] virtual bool                IsActionMapEnabled(COM::StringView mapName) const noexcept = 0;
    [[nodiscard]] virtual InputRoutingConfig  GetRouting() const noexcept                              = 0;

    // Seatless queries are the primary surface. Actions resolve to the
    // active seat -- the seat that most recently produced input, owned by
    // the runtime rather than baked into callers as kPrimarySeat. When code
    // iterates players itself (local split-screen), use ActionForSeat /
    // ForSeat instead.
    [[nodiscard]] virtual ActionState     Action(ActionID id) const noexcept                       = 0;
    [[nodiscard]] virtual ActionState     ActionForSeat(ActionID id, PlayerSeat seat) const noexcept = 0;
    [[nodiscard]] virtual InputDeviceKind LastActiveDevice() const noexcept                       = 0;

    // Reflects a plain aggregate struct of ActionState / bool / float / Axis2DValue
    // fields and reads each "<map>.<snake_case_field>" action in one call.
    template <typename T>
    [[nodiscard]] auto Read(std::string_view mapName) const noexcept -> T;

    template <typename T>
        requires TemplatedDetail::HasStaticActionMapName<T>
    [[nodiscard]] auto Read() const noexcept -> T;

    // Seat-bound view for player-iterating code (split-screen).
    [[nodiscard]] auto ForSeat(PlayerSeat seat) const noexcept -> SeatReader {
        return SeatReader {this, seat};
    }
    [[nodiscard]] virtual BindingCaptureStatus CaptureStatus() const noexcept = 0;

  protected:
    ~IActionReader() = default;
};

static_assert(COM::AuditInterfaceABI<IActionReader>(), "IActionReader violates the COM ABI rules.");

} // namespace ZHLN

