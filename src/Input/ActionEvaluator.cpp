// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ActionEvaluator.hpp"
#include <Zahlen/Core/EnumFlags.hpp>
#include <algorithm>
#include <bitset>
#include <cmath>
#include <numeric>
#include <span>

namespace ZHLN {

namespace {

struct SeatConsumptionMask {
    std::bitset<kKeyCodeCount>       keys {};
    std::bitset<kGamepadButtonCount> gamepadButtons {};
    EnumBitMask<GamepadAxis>         gamepadAxes {};
    bool                             mouseMotionX = false;
    bool                             mouseMotionY = false;
    bool                             mouseWheel   = false;

    [[nodiscard]] auto IsKeyConsumed(KeyCode key) const noexcept -> bool {
        const size_t idx = EnumIndex(key);
        return key != KeyCode::Unknown && idx < kKeyCodeCount && keys.test(idx);
    }

    void MarkKey(KeyCode key) noexcept {
        const size_t idx = EnumIndex(key);
        if (key != KeyCode::Unknown && idx < kKeyCodeCount) {
            keys.set(idx);
        }
    }

    [[nodiscard]] auto IsGamepadButtonConsumed(GamepadButton button) const noexcept -> bool {
        const size_t idx = EnumIndex(button);
        return idx < kGamepadButtonCount && gamepadButtons.test(idx);
    }

    void MarkGamepadButton(GamepadButton button) noexcept {
        const size_t idx = EnumIndex(button);
        if (idx < kGamepadButtonCount) {
            gamepadButtons.set(idx);
        }
    }
};

struct BindingEvalSample {
    float           x      = 0.0f;
    float           y      = 0.0f;
    bool            active = false;
    InputDeviceKind device = InputDeviceKind::KeyboardMouse;
};

[[nodiscard]] auto CheckBindingModifiers(
    const InputState& kbm, KeyModifiers required, bool strict, UiCaptureState uiCapture, bool bypassUiCapture
) noexcept -> bool {
    const UiCaptureState effective = bypassUiCapture ? UiCaptureState {} : uiCapture;
    const KeyModifiers   current   = kbm.Modifiers(effective);
    if (strict) {
        return current == required;
    }
    return (current & required) == required;
}

[[nodiscard]] constexpr auto IsValidKeyCode(KeyCode key) noexcept -> bool {
    return key != KeyCode::Unknown && EnumIndex(key) < kKeyCodeCount;
}

[[nodiscard]] constexpr auto IsValidGamepadButton(GamepadButton button) noexcept -> bool {
    return EnumIndex(button) < kGamepadButtonCount;
}

[[nodiscard]] constexpr auto IsValidGamepadAxis(GamepadAxis axis) noexcept -> bool {
    return EnumIndex(axis) < kGamepadAxisCount;
}

[[nodiscard]] auto KeyDownForBinding(
    const InputState& kbm, KeyCode key, UiCaptureState uiCapture, bool bypassUiCapture
) noexcept -> bool {
    if (!IsValidKeyCode(key)) {
        return false;
    }
    const UiCaptureState effective = bypassUiCapture ? UiCaptureState {} : uiCapture;
    if (const auto mb = MouseButtonFromKeyCode(key); mb.has_value()) {
        return kbm.IsMouseButtonDown(*mb, effective);
    }
    return kbm.IsKeyDown(key, effective);
}

[[nodiscard]] auto KeyPressedEdgeForBinding(
    const InputState& kbm, KeyCode key, UiCaptureState uiCapture, bool bypassUiCapture
) noexcept -> bool {
    if (!IsValidKeyCode(key)) {
        return false;
    }
    const UiCaptureState effective = bypassUiCapture ? UiCaptureState {} : uiCapture;
    if (const auto mb = MouseButtonFromKeyCode(key); mb.has_value()) {
        return kbm.IsMouseButtonPressed(*mb, effective);
    }
    return kbm.IsKeyPressed(key, effective);
}

[[nodiscard]] auto EvaluateSingleBinding(
    const InputBinding& binding, ActionKind actionKind, float actionThreshold, const InputState* kbm, UiCaptureState uiCapture,
    std::span<const GamepadState* const> seatGamepads, const SeatConsumptionMask& consumed
) noexcept -> BindingEvalSample {
    BindingEvalSample out {};

    const auto evalKeyLike = [&](KeyCode keyCode, KeyModifiers mods, bool strictMods, bool bypassUiCapture, float scale) noexcept {
        if (kbm == nullptr || !IsValidKeyCode(keyCode) || consumed.IsKeyConsumed(keyCode)) {
            return;
        }
        if (!CheckBindingModifiers(*kbm, mods, strictMods, uiCapture, bypassUiCapture)) {
            return;
        }
        const bool isDown    = KeyDownForBinding(*kbm, keyCode, uiCapture, bypassUiCapture);
        const bool tapRising = KeyPressedEdgeForBinding(*kbm, keyCode, uiCapture, bypassUiCapture);
        if (isDown || tapRising) {
            out.active = true;
            out.x      = scale;
            out.device = InputDeviceKind::KeyboardMouse;
        }
    };

    switch (binding.kind) {
        case InputBindingKind::None:
            break;

        case InputBindingKind::Key:
            evalKeyLike(binding.keys[0], binding.modifiers, binding.strictModifiers, binding.bypassUiCapture, binding.scaleX);
            break;

        case InputBindingKind::MouseButton:
            evalKeyLike(ToKeyCode(binding.mouseButton), binding.modifiers, binding.strictModifiers, binding.bypassUiCapture, binding.scaleX);
            break;

        case InputBindingKind::KeyChord: {
            const KeyCode k0 = binding.keys[0];
            const KeyCode k1 = binding.keys[1];
            if (kbm == nullptr || !IsValidKeyCode(k0) || !IsValidKeyCode(k1)) {
                break;
            }
            if (consumed.IsKeyConsumed(k0) || consumed.IsKeyConsumed(k1)) {
                break;
            }
            if (!CheckBindingModifiers(*kbm, binding.modifiers, binding.strictModifiers, uiCapture, binding.bypassUiCapture)) {
                break;
            }
            const bool d0 = KeyDownForBinding(*kbm, k0, uiCapture, binding.bypassUiCapture) ||
                            KeyPressedEdgeForBinding(*kbm, k0, uiCapture, binding.bypassUiCapture);
            const bool d1 = KeyDownForBinding(*kbm, k1, uiCapture, binding.bypassUiCapture) ||
                            KeyPressedEdgeForBinding(*kbm, k1, uiCapture, binding.bypassUiCapture);
            if (d0 && d1) {
                out.active = true;
                out.x      = binding.scaleX;
                out.device = InputDeviceKind::KeyboardMouse;
            }
            break;
        }

        case InputBindingKind::MouseDeltaX: {
            if (kbm == nullptr || consumed.mouseMotionX) {
                break;
            }
            const float dx = kbm->GetMouseDeltaX(binding.bypassUiCapture ? UiCaptureState {} : uiCapture);
            if (std::abs(dx) > 1e-6f) {
                out.x      = dx * binding.scaleX;
                out.active = std::abs(out.x) >= actionThreshold || actionKind != ActionKind::Digital;
                out.device = InputDeviceKind::KeyboardMouse;
            }
            break;
        }

        case InputBindingKind::MouseDeltaY: {
            if (kbm == nullptr || consumed.mouseMotionY) {
                break;
            }
            const float dy = kbm->GetMouseDeltaY(binding.bypassUiCapture ? UiCaptureState {} : uiCapture);
            if (std::abs(dy) > 1e-6f) {
                out.x      = dy * binding.scaleX;
                out.active = std::abs(out.x) >= actionThreshold || actionKind != ActionKind::Digital;
                out.device = InputDeviceKind::KeyboardMouse;
            }
            break;
        }

        case InputBindingKind::MouseDelta2D: {
            if (kbm == nullptr || (consumed.mouseMotionX && consumed.mouseMotionY)) {
                break;
            }
            const float dx = consumed.mouseMotionX ? 0.0f : kbm->GetMouseDeltaX(binding.bypassUiCapture ? UiCaptureState {} : uiCapture);
            const float dy = consumed.mouseMotionY ? 0.0f : kbm->GetMouseDeltaY(binding.bypassUiCapture ? UiCaptureState {} : uiCapture);
            if (std::abs(dx) > 1e-6f || std::abs(dy) > 1e-6f) {
                out.x      = dx * binding.scaleX;
                out.y      = dy * binding.scaleY;
                out.active = true;
                out.device = InputDeviceKind::KeyboardMouse;
            }
            break;
        }

        case InputBindingKind::MouseWheel: {
            if (kbm == nullptr || consumed.mouseWheel) {
                break;
            }
            const float w = kbm->GetMouseWheel(binding.bypassUiCapture ? UiCaptureState {} : uiCapture);
            if (std::abs(w) > 1e-6f) {
                out.x      = w * binding.scaleX;
                out.active = (actionKind == ActionKind::Digital) ? (std::abs(out.x) >= 0.01f) : true;
                out.device = InputDeviceKind::KeyboardMouse;
            }
            break;
        }

        case InputBindingKind::GamepadButton: {
            const GamepadButton btn = binding.gamepadButtons[0];
            if (!IsValidGamepadButton(btn) || consumed.IsGamepadButtonConsumed(btn)) {
                break;
            }
            for (const GamepadState* gp : seatGamepads) {
                if (gp != nullptr && (gp->IsButtonDown(btn) || gp->IsButtonPressed(btn))) {
                    out.active = true;
                    out.x      = binding.scaleX;
                    out.device = InputDeviceKind::Gamepad;
                    break;
                }
            }
            break;
        }

        case InputBindingKind::GamepadChord: {
            const GamepadButton b0 = binding.gamepadButtons[0];
            const GamepadButton b1 = binding.gamepadButtons[1];
            if (!IsValidGamepadButton(b0) || !IsValidGamepadButton(b1)) {
                break;
            }
            if (consumed.IsGamepadButtonConsumed(b0) || consumed.IsGamepadButtonConsumed(b1)) {
                break;
            }
            for (const GamepadState* gp : seatGamepads) {
                if (gp == nullptr) {
                    continue;
                }
                const bool d0 = gp->IsButtonDown(b0) || gp->IsButtonPressed(b0);
                const bool d1 = gp->IsButtonDown(b1) || gp->IsButtonPressed(b1);
                if (d0 && d1) {
                    out.active = true;
                    out.x      = binding.scaleX;
                    out.device = InputDeviceKind::Gamepad;
                    break;
                }
            }
            break;
        }

        case InputBindingKind::GamepadAxis1D: {
            const GamepadAxis axis = binding.gamepadAxes[0];
            if (!IsValidGamepadAxis(axis) || consumed.gamepadAxes.Contains(axis)) {
                break;
            }
            const float thresh = (binding.threshold > 0.0f) ? binding.threshold : actionThreshold;
            float       best   = 0.0f;
            for (const GamepadState* gp : seatGamepads) {
                if (gp == nullptr) {
                    continue;
                }
                const float v = gp->Axis(axis) * binding.scaleX;
                if (std::abs(v) > std::abs(best)) {
                    best = v;
                }
            }
            if (actionKind == ActionKind::Digital) {
                if (std::abs(best) >= thresh) {
                    out.active = true;
                    out.x      = best;
                    out.device = InputDeviceKind::Gamepad;
                }
            } else if (std::abs(best) > 1e-5f) {
                out.active = std::abs(best) >= thresh;
                out.x      = best;
                out.device = InputDeviceKind::Gamepad;
            }
            break;
        }

        case InputBindingKind::Composite1DKeys: {
            if (kbm == nullptr) {
                break;
            }
            float sum = 0.0f;
            if (!consumed.IsKeyConsumed(binding.keys[0]) && KeyDownForBinding(*kbm, binding.keys[0], uiCapture, binding.bypassUiCapture)) {
                sum -= 1.0f;
            }
            if (!consumed.IsKeyConsumed(binding.keys[1]) && KeyDownForBinding(*kbm, binding.keys[1], uiCapture, binding.bypassUiCapture)) {
                sum += 1.0f;
            }
            if (std::abs(sum) > 1e-5f) {
                out.x      = sum * binding.scaleX;
                out.active = true;
                out.device = InputDeviceKind::KeyboardMouse;
            }
            break;
        }

        case InputBindingKind::Composite1DGamepad: {
            const GamepadButton neg  = binding.gamepadButtons[0];
            const GamepadButton pos  = binding.gamepadButtons[1];
            float               best = 0.0f;
            for (const GamepadState* gp : seatGamepads) {
                if (gp == nullptr) {
                    continue;
                }
                float sum = 0.0f;
                if (IsValidGamepadButton(neg) && !consumed.IsGamepadButtonConsumed(neg) && gp->IsButtonDown(neg)) {
                    sum -= 1.0f;
                }
                if (IsValidGamepadButton(pos) && !consumed.IsGamepadButtonConsumed(pos) && gp->IsButtonDown(pos)) {
                    sum += 1.0f;
                }
                if (std::abs(sum) > std::abs(best)) {
                    best = sum;
                }
            }
            if (std::abs(best) > 1e-5f) {
                out.x      = best * binding.scaleX;
                out.active = true;
                out.device = InputDeviceKind::Gamepad;
            }
            break;
        }

        case InputBindingKind::Composite2DKeys: {
            if (kbm == nullptr) {
                break;
            }
            float x = 0.0f;
            float y = 0.0f;
            if (!consumed.IsKeyConsumed(binding.keys[0]) && KeyDownForBinding(*kbm, binding.keys[0], uiCapture, binding.bypassUiCapture)) {
                y += 1.0f;
            }
            if (!consumed.IsKeyConsumed(binding.keys[1]) && KeyDownForBinding(*kbm, binding.keys[1], uiCapture, binding.bypassUiCapture)) {
                y -= 1.0f;
            }
            if (!consumed.IsKeyConsumed(binding.keys[2]) && KeyDownForBinding(*kbm, binding.keys[2], uiCapture, binding.bypassUiCapture)) {
                x -= 1.0f;
            }
            if (!consumed.IsKeyConsumed(binding.keys[3]) && KeyDownForBinding(*kbm, binding.keys[3], uiCapture, binding.bypassUiCapture)) {
                x += 1.0f;
            }
            if (std::abs(x) > 1e-5f || std::abs(y) > 1e-5f) {
                out.x      = x * binding.scaleX;
                out.y      = y * binding.scaleY;
                out.active = true;
                out.device = InputDeviceKind::KeyboardMouse;
            }
            break;
        }

        case InputBindingKind::Composite2DGamepad: {
            const GamepadButton up    = binding.gamepadButtons[0];
            const GamepadButton down  = binding.gamepadButtons[1];
            const GamepadButton left  = binding.gamepadButtons[2];
            const GamepadButton right = binding.gamepadButtons[3];
            for (const GamepadState* gp : seatGamepads) {
                if (gp == nullptr) {
                    continue;
                }
                float x = 0.0f;
                float y = 0.0f;
                if (IsValidGamepadButton(up) && !consumed.IsGamepadButtonConsumed(up) && gp->IsButtonDown(up)) {
                    y += 1.0f;
                }
                if (IsValidGamepadButton(down) && !consumed.IsGamepadButtonConsumed(down) && gp->IsButtonDown(down)) {
                    y -= 1.0f;
                }
                if (IsValidGamepadButton(left) && !consumed.IsGamepadButtonConsumed(left) && gp->IsButtonDown(left)) {
                    x -= 1.0f;
                }
                if (IsValidGamepadButton(right) && !consumed.IsGamepadButtonConsumed(right) && gp->IsButtonDown(right)) {
                    x += 1.0f;
                }
                if (std::abs(x) > 1e-5f || std::abs(y) > 1e-5f) {
                    out.x      = x * binding.scaleX;
                    out.y      = y * binding.scaleY;
                    out.active = true;
                    out.device = InputDeviceKind::Gamepad;
                    break;
                }
            }
            break;
        }

        case InputBindingKind::GamepadStick2D: {
            const GamepadAxis xAxis = binding.gamepadAxes[0];
            const GamepadAxis yAxis = binding.gamepadAxes[1];
            if (!IsValidGamepadAxis(xAxis) || !IsValidGamepadAxis(yAxis)) {
                break;
            }
            if (consumed.gamepadAxes.Contains(xAxis) || consumed.gamepadAxes.Contains(yAxis)) {
                break;
            }
            float bestLenSq = 0.0f;
            for (const GamepadState* gp : seatGamepads) {
                if (gp == nullptr) {
                    continue;
                }
                float sx = 0.0f;
                float sy = 0.0f;
                if (xAxis == GamepadAxis::LeftX && yAxis == GamepadAxis::LeftY) {
                    const StickSample stick = gp->LeftStick();
                    sx                      = stick.x;
                    sy                      = stick.y;
                } else if (xAxis == GamepadAxis::RightX && yAxis == GamepadAxis::RightY) {
                    const StickSample stick = gp->RightStick();
                    sx                      = stick.x;
                    sy                      = stick.y;
                } else {
                    sx = gp->Axis(xAxis);
                    sy = gp->Axis(yAxis);
                }
                sx *= binding.scaleX;
                sy *= binding.scaleY;
                const float lenSq = (sx * sx) + (sy * sy);
                if (lenSq > bestLenSq) {
                    bestLenSq  = lenSq;
                    out.x      = sx;
                    out.y      = sy;
                    out.active = lenSq > 1e-5f;
                    out.device = InputDeviceKind::Gamepad;
                }
            }
            break;
        }
    }

    return out;
}

void MarkBindingConsumed(
    const InputBinding& binding, const InputState* kbm, UiCaptureState uiCapture, std::span<const GamepadState* const> seatGamepads,
    SeatConsumptionMask& consumed
) noexcept {
    switch (binding.kind) {
        case InputBindingKind::None:
            break;
        case InputBindingKind::Key:
            consumed.MarkKey(binding.keys[0]);
            break;
        case InputBindingKind::MouseButton:
            consumed.MarkKey(ToKeyCode(binding.mouseButton));
            break;
        case InputBindingKind::KeyChord:
            consumed.MarkKey(binding.keys[0]);
            consumed.MarkKey(binding.keys[1]);
            break;
        case InputBindingKind::MouseDeltaX:
            consumed.mouseMotionX = true;
            break;
        case InputBindingKind::MouseDeltaY:
            consumed.mouseMotionY = true;
            break;
        case InputBindingKind::MouseDelta2D:
            consumed.mouseMotionX = true;
            consumed.mouseMotionY = true;
            break;
        case InputBindingKind::MouseWheel:
            consumed.mouseWheel = true;
            break;
        case InputBindingKind::GamepadButton:
            consumed.MarkGamepadButton(binding.gamepadButtons[0]);
            break;
        case InputBindingKind::GamepadChord:
            consumed.MarkGamepadButton(binding.gamepadButtons[0]);
            consumed.MarkGamepadButton(binding.gamepadButtons[1]);
            break;
        case InputBindingKind::GamepadAxis1D:
            if (IsValidGamepadAxis(binding.gamepadAxes[0])) {
                consumed.gamepadAxes.Set(binding.gamepadAxes[0]);
            }
            break;
        case InputBindingKind::Composite1DKeys:
            if (kbm != nullptr) {
                for (const KeyCode k : {binding.keys[0], binding.keys[1]}) {
                    if (KeyDownForBinding(*kbm, k, uiCapture, binding.bypassUiCapture)) {
                        consumed.MarkKey(k);
                    }
                }
            }
            break;
        case InputBindingKind::Composite1DGamepad:
            for (const GamepadState* gp : seatGamepads) {
                if (gp == nullptr) {
                    continue;
                }
                for (const GamepadButton b : {binding.gamepadButtons[0], binding.gamepadButtons[1]}) {
                    if (IsValidGamepadButton(b) && gp->IsButtonDown(b)) {
                        consumed.MarkGamepadButton(b);
                    }
                }
            }
            break;
        case InputBindingKind::Composite2DKeys:
            if (kbm != nullptr) {
                for (const KeyCode k : binding.keys) {
                    if (KeyDownForBinding(*kbm, k, uiCapture, binding.bypassUiCapture)) {
                        consumed.MarkKey(k);
                    }
                }
            }
            break;
        case InputBindingKind::Composite2DGamepad:
            for (const GamepadState* gp : seatGamepads) {
                if (gp == nullptr) {
                    continue;
                }
                for (const GamepadButton b : binding.gamepadButtons) {
                    if (IsValidGamepadButton(b) && gp->IsButtonDown(b)) {
                        consumed.MarkGamepadButton(b);
                    }
                }
            }
            break;
        case InputBindingKind::GamepadStick2D:
            if (IsValidGamepadAxis(binding.gamepadAxes[0]) && IsValidGamepadAxis(binding.gamepadAxes[1])) {
                consumed.gamepadAxes.Set(binding.gamepadAxes[0]);
                consumed.gamepadAxes.Set(binding.gamepadAxes[1]);
            }
            break;
    }
}

} // namespace

void ActionEvaluator::BeginFrame() noexcept {
    for (auto& entries : _seatActions) {
        for (EvaluatedActionEntry& entry : entries) {
            entry.previous = entry.current;
        }
    }
}

void ActionEvaluator::Evaluate(const ActionMapStore& store, const DeviceRouter& devices) {
    const auto actionMaps = store.ActionMaps();

    // Sort indices into `actionMaps` by descending priority (preserving registration order on ties).
    _mapOrder.resize(actionMaps.size());
    std::iota(_mapOrder.begin(), _mapOrder.end(), size_t {0});
    std::stable_sort(_mapOrder.begin(), _mapOrder.end(), [&](size_t a, size_t b) noexcept {
        return actionMaps[a].Priority() > actionMaps[b].Priority();
    });

    for (size_t seatIdxRaw = 0; seatIdxRaw < kMaxPlayerSeats; ++seatIdxRaw) {
        const PlayerSeat      seatIdx {static_cast<uint8_t>(seatIdxRaw)};
        const InputState*     kbm              = devices.SeatReceivesKeyboardMouse(seatIdx) ? &devices.SeatKeyboardMouse(seatIdx) : nullptr;
        const UiCaptureState  uiCapture        = devices.UiCapture(seatIdx);
        const InputDeviceKind lastActiveDevice = devices.LastActiveDevice(seatIdx);
        auto&                 seatEntries      = _seatActions[seatIdxRaw];

        std::array<const GamepadState*, kMaxGamepads> seatPadBuf {};
        size_t                                        seatPadCount = 0;
        for (size_t g = 0; g < kMaxGamepads; ++g) {
            if (const auto gp = devices.Gamepad(GamepadSlot {static_cast<uint8_t>(g)}); gp && gp->assignedSeat == seatIdx) {
                seatPadBuf[seatPadCount++] = &(*gp);
            }
        }
        const std::span<const GamepadState* const> seatPads(seatPadBuf.data(), seatPadCount);

        // Reset current frame values before re-evaluating against `entry.previous` (which holds Frame N-1).
        for (EvaluatedActionEntry& entry : seatEntries) {
            entry.current = ActionState {.activeDevice = lastActiveDevice};
        }

        const auto findOrCreateEntry = [&](ActionID id) -> EvaluatedActionEntry& {
            for (EvaluatedActionEntry& e : seatEntries) {
                if (e.id == id) {
                    return e;
                }
            }
            seatEntries.push_back(EvaluatedActionEntry {.id = id});
            return seatEntries.back();
        };

        SeatConsumptionMask consumed {};
        bool                blockedByModalMap = false;

        for (size_t mapIdx : _mapOrder) {
            const InputActionMap& map = actionMaps[mapIdx];
            if (!map.EnabledForSeat(seatIdx)) {
                continue;
            }

            if (!blockedByModalMap) {
                const auto actions = map.Actions();

                // Evaluate higher-specificity actions (e.g., Ctrl+S or LB+RB chords) before plain
                // single-key actions within the same map so chords cleanly preempt overlapping keys.
                _actionOrder.resize(actions.size());
                std::iota(_actionOrder.begin(), _actionOrder.end(), size_t {0});
                std::stable_sort(_actionOrder.begin(), _actionOrder.end(), [&](size_t lhs, size_t rhs) noexcept {
                    uint32_t maxL = 0;
                    for (const InputBinding& b : actions[lhs].Bindings()) {
                        maxL = std::max(maxL, b.Specificity());
                    }
                    uint32_t maxR = 0;
                    for (const InputBinding& b : actions[rhs].Bindings()) {
                        maxR = std::max(maxR, b.Specificity());
                    }
                    return maxL > maxR;
                });

                for (size_t actIdx : _actionOrder) {
                    const InputAction&    action = actions[actIdx];
                    EvaluatedActionEntry& entry  = findOrCreateEntry(action.Id());

                    float           accumX     = 0.0f;
                    float           accumY     = 0.0f;
                    bool            anyActive  = false;
                    InputDeviceKind winningDev = lastActiveDevice;

                    for (const InputBinding& binding : action.Bindings()) {
                        const BindingEvalSample sample = EvaluateSingleBinding(
                            binding, action.Kind(), action.ActuationThreshold(), kbm, uiCapture, seatPads, consumed
                        );
                        if (!sample.active && std::abs(sample.x) <= 1e-6f && std::abs(sample.y) <= 1e-6f) {
                            continue;
                        }

                        if (action.Kind() == ActionKind::Digital) {
                            if (sample.active) {
                                anyActive  = true;
                                accumX     = std::abs(sample.x) > std::abs(accumX) ? sample.x : (accumX == 0.0f ? 1.0f : accumX);
                                winningDev = sample.device;
                                if (map.ConsumePhysicalInputs()) {
                                    MarkBindingConsumed(binding, kbm, uiCapture, seatPads, consumed);
                                }
                            }
                        } else if (action.Kind() == ActionKind::Axis1D) {
                            accumX += sample.x;
                            anyActive  = anyActive || sample.active || std::abs(sample.x) >= action.ActuationThreshold();
                            winningDev = sample.device;
                            if (map.ConsumePhysicalInputs() && std::abs(sample.x) > 1e-5f) {
                                MarkBindingConsumed(binding, kbm, uiCapture, seatPads, consumed);
                            }
                        } else {
                            accumX += sample.x;
                            accumY += sample.y;
                            anyActive  = true;
                            winningDev = sample.device;
                            if (map.ConsumePhysicalInputs() && (std::abs(sample.x) > 1e-5f || std::abs(sample.y) > 1e-5f)) {
                                MarkBindingConsumed(binding, kbm, uiCapture, seatPads, consumed);
                            }
                        }
                    }

                    if (action.Kind() == ActionKind::Axis1D && action.ClampUnitCircle()) {
                        accumX = std::clamp(accumX, -1.0f, 1.0f);
                    } else if (action.Kind() == ActionKind::Axis2D && action.ClampUnitCircle()) {
                        const float mag = std::sqrt((accumX * accumX) + (accumY * accumY));
                        if (mag > 1.0f) {
                            accumX /= mag;
                            accumY /= mag;
                        }
                    }

                    bool isDown = false;
                    if (action.Kind() == ActionKind::Digital) {
                        isDown = anyActive;
                        if (isDown && std::abs(accumX) <= 1e-6f) {
                            accumX = 1.0f;
                        }
                    } else if (action.Kind() == ActionKind::Axis1D) {
                        isDown = std::abs(accumX) >= action.ActuationThreshold();
                    } else {
                        const float mag = std::sqrt((accumX * accumX) + (accumY * accumY));
                        isDown          = mag >= action.ActuationThreshold();
                    }

                    // Merge across multiple enabled maps sharing the same ActionID cleanly (OR digital, sum/clamp axes).
                    if (entry.current.down || std::abs(entry.current.x) > 1e-6f || std::abs(entry.current.y) > 1e-6f) {
                        entry.current.x += accumX;
                        entry.current.y += accumY;
                        if (action.ClampUnitCircle()) {
                            if (action.Kind() == ActionKind::Axis1D) {
                                entry.current.x = std::clamp(entry.current.x, -1.0f, 1.0f);
                            } else if (action.Kind() == ActionKind::Axis2D) {
                                const float mag = std::sqrt((entry.current.x * entry.current.x) + (entry.current.y * entry.current.y));
                                if (mag > 1.0f) {
                                    entry.current.x /= mag;
                                    entry.current.y /= mag;
                                }
                            }
                        }
                        entry.current.down = entry.current.down || isDown;
                    } else {
                        entry.current.x    = accumX;
                        entry.current.y    = accumY;
                        entry.current.down = isDown;
                    }

                    if (anyActive || isDown) {
                        entry.current.activeDevice = winningDev;
                    }
                }

                if (map.BlocksLowerPriority()) {
                    blockedByModalMap = true;
                }
            }
        }

        // Finalize digital edge states (`pressed`, `held`, `released`) relative to `entry.previous` (Frame N-1).
        for (EvaluatedActionEntry& entry : seatEntries) {
            const bool wasDown     = entry.previous.down;
            const bool nowDown     = entry.current.down;
            entry.current.pressed  = nowDown && !wasDown;
            entry.current.held     = nowDown && wasDown;
            entry.current.released = !nowDown && wasDown;
        }
    }
}

auto ActionEvaluator::Action(ActionID id, const DeviceRouter& devices, PlayerSeat seat) const noexcept -> ActionState {
    if (!seat.IsValid() || !id.IsValid()) {
        return {};
    }
    for (const EvaluatedActionEntry& entry : _seatActions[seat.Index()]) {
        if (entry.id == id) {
            return entry.current;
        }
    }
    return ActionState {.activeDevice = devices.LastActiveDevice(seat)};
}

} // namespace ZHLN
