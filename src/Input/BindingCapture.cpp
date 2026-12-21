// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "BindingCapture.hpp"
#include <cmath>
#include <cstddef>

namespace ZHLN {

namespace {

[[nodiscard]] constexpr auto IsModifierKeyCode(KeyCode key) noexcept -> bool {
    switch (key) {
        case KeyCode::LShift:
        case KeyCode::RShift:
        case KeyCode::LControl:
        case KeyCode::RControl:
        case KeyCode::LAlt:
        case KeyCode::RAlt:
        case KeyCode::LSuper:
        case KeyCode::RSuper:
            return true;
        default:
            return false;
    }
}

} // namespace

void BindingCapture::Begin(PlayerSeat seat, bool captureAxes, KeyCode cancelKey) noexcept {
    _session = CaptureSession {
        .status      = BindingCaptureStatus::Waiting,
        .seat        = seat,
        .captureAxes = captureAxes,
        .cancelKey   = cancelKey,
        .latchedMod  = KeyCode::Unknown,
        .result      = {},
    };
}

void BindingCapture::Cancel() noexcept {
    _session.status     = BindingCaptureStatus::Cancelled;
    _session.latchedMod = KeyCode::Unknown;
    _session.result.reset();
}

auto BindingCapture::TakeResult() noexcept -> Optional<InputBinding> {
    if (_session.status != BindingCaptureStatus::Captured || !_session.result.has_value()) {
        return {};
    }
    Optional<InputBinding> out = _session.result;
    _session                   = CaptureSession {};
    return out;
}

void BindingCapture::Update(const DeviceRouter& devices) noexcept {
    if (_session.status != BindingCaptureStatus::Waiting) {
        return;
    }
    if (!_session.seat.IsValid()) {
        _session.status = BindingCaptureStatus::Cancelled;
        return;
    }

    if (devices.SeatReceivesKeyboardMouse(_session.seat)) {
        const auto& kbm = devices.SeatKeyboardMouse(_session.seat);
        if (_session.cancelKey != KeyCode::Unknown && kbm.IsKeyPressed(_session.cancelKey)) {
            _session.status     = BindingCaptureStatus::Cancelled;
            _session.latchedMod = KeyCode::Unknown;
            return;
        }

        // Check non-modifier keys and mouse buttons first so e.g. holding Ctrl + pressing R captures Key(R, Ctrl).
        for (size_t k = 1; k < kKeyCodeCount; ++k) {
            const auto kc = static_cast<KeyCode>(k);
            if (kc == _session.cancelKey) {
                continue;
            }
            if (IsModifierKeyCode(kc)) {
                if (kbm.IsKeyPressed(kc)) {
                    _session.latchedMod = kc;
                }
                continue;
            }
            if (const auto mb = MouseButtonFromKeyCode(kc); mb.has_value()) {
                if (kbm.IsMouseButtonPressed(*mb)) {
                    _session.result     = InputBinding::Mouse(*mb, kbm.Modifiers());
                    _session.status     = BindingCaptureStatus::Captured;
                    _session.latchedMod = KeyCode::Unknown;
                    return;
                }
            } else if (kbm.IsKeyPressed(kc)) {
                _session.result     = InputBinding::Key(kc, kbm.Modifiers());
                _session.status     = BindingCaptureStatus::Captured;
                _session.latchedMod = KeyCode::Unknown;
                return;
            }
        }

        // Standalone modifier key bound on clean release without any chorded key.
        if (_session.latchedMod != KeyCode::Unknown && kbm.IsKeyReleased(_session.latchedMod)) {
            _session.result     = InputBinding::Key(_session.latchedMod);
            _session.status     = BindingCaptureStatus::Captured;
            _session.latchedMod = KeyCode::Unknown;
            return;
        }
    }

    for (size_t slot = 0; slot < kMaxGamepads; ++slot) {
        const auto gp = devices.Gamepad(GamepadSlot {static_cast<uint8_t>(slot)});
        if (!gp || gp->assignedSeat != _session.seat) {
            continue;
        }
        // Check 2-button gamepad chord if one button is held while a second is pressed.
        for (size_t b = 0; b < kGamepadButtonCount; ++b) {
            const auto pressedBtn = static_cast<GamepadButton>(b);
            if (!gp->IsButtonPressed(pressedBtn)) {
                continue;
            }
            for (size_t heldIdx = 0; heldIdx < kGamepadButtonCount; ++heldIdx) {
                if (heldIdx == b) {
                    continue;
                }
                const auto heldBtn = static_cast<GamepadButton>(heldIdx);
                if (gp->IsButtonHeld(heldBtn)) {
                    _session.result = InputBinding::GamepadChord(heldBtn, pressedBtn);
                    _session.status = BindingCaptureStatus::Captured;
                    return;
                }
            }
            _session.result = InputBinding::GamepadBtn(pressedBtn);
            _session.status = BindingCaptureStatus::Captured;
            return;
        }

        if (_session.captureAxes) {
            for (size_t a = 0; a < kGamepadAxisCount; ++a) {
                const auto  axis = static_cast<GamepadAxis>(a);
                const float val  = gp->Axis(axis);
                if (std::abs(val) >= 0.65f) {
                    _session.result = InputBinding::GamepadAxis1D(axis, val < 0.0f ? -1.0f : 1.0f);
                    _session.status = BindingCaptureStatus::Captured;
                    return;
                }
            }
        }
    }
}

} // namespace ZHLN
