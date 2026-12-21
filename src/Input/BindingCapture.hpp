// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Input/DeviceRouter.hpp>
#include <Zahlen/Core/Optional.hpp>
#include <Zahlen/Input/ActionValues.hpp>
#include <Zahlen/Input/Input.hpp>

namespace ZHLN {

// Interactive key/button/axis binding capture state machine.
class BindingCapture {
  public:
    BindingCapture()  = default;
    ~BindingCapture() = default;

    BindingCapture(const BindingCapture&)                        = delete;
    auto operator=(const BindingCapture&) -> BindingCapture&     = delete;
    BindingCapture(BindingCapture&&) noexcept                    = default;
    auto operator=(BindingCapture&&) noexcept -> BindingCapture& = default;

    void Begin(PlayerSeat seat = kPrimarySeat, bool captureAxes = false, KeyCode cancelKey = KeyCode::Escape) noexcept;
    void Cancel() noexcept;
    [[nodiscard]] auto Status() const noexcept -> BindingCaptureStatus {
        return _session.status;
    }
    [[nodiscard]] auto TakeResult() noexcept -> Optional<InputBinding>;
    void Update(const DeviceRouter& devices) noexcept;

  private:
    struct CaptureSession {
        BindingCaptureStatus   status      = BindingCaptureStatus::Idle;
        PlayerSeat             seat        = kPrimarySeat;
        bool                   captureAxes = false;
        KeyCode                cancelKey   = KeyCode::Escape;
        KeyCode                latchedMod  = KeyCode::Unknown;
        Optional<InputBinding> result {};
    };

    CaptureSession _session {};
};

} // namespace ZHLN
