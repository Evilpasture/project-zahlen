// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Input/ActionMap.hpp>
#include <Input/DeviceRouter.hpp>
#include <Zahlen/Input/ActionValues.hpp>
#include <Zahlen/Input/Input.hpp>
#include <array>
#include <cstddef>
#include <vector>

namespace ZHLN {

// Evaluates authored action maps against physical device state with chord
// specificity ordering, consumption masks, modal blocking, and per-seat
// previous/current edge tracking. Reuses internal sort scratch buffers so
// steady-state evaluation performs no per-frame heap allocations.
class ActionEvaluator {
  public:
    ActionEvaluator()  = default;
    ~ActionEvaluator() = default;

    ActionEvaluator(const ActionEvaluator&)                        = delete;
    auto operator=(const ActionEvaluator&) -> ActionEvaluator&     = delete;
    ActionEvaluator(ActionEvaluator&&) noexcept                    = default;
    auto operator=(ActionEvaluator&&) noexcept -> ActionEvaluator& = default;

    void BeginFrame() noexcept;
    void Evaluate(const ActionMapStore& store, const DeviceRouter& devices);

    [[nodiscard]] auto Action(ActionID id, const DeviceRouter& devices, PlayerSeat seat = kPrimarySeat) const noexcept -> ActionState;

  private:
    struct EvaluatedActionEntry {
        ActionID    id {};
        ActionState previous {};
        ActionState current {};
    };

    std::array<std::vector<EvaluatedActionEntry>, kMaxPlayerSeats> _seatActions {};
    std::vector<size_t>                                            _mapOrder;
    std::vector<size_t>                                            _actionOrder;
};

} // namespace ZHLN
