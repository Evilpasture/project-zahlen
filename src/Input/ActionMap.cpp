// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ActionMap.hpp"
#include <algorithm>
#include <utility>

namespace ZHLN {

auto BindingsOverlapPhysically(const InputBinding& a, const InputBinding& b) noexcept -> bool {
    if (a.kind == InputBindingKind::None || b.kind == InputBindingKind::None) {
        return false;
    }
    if (a == b) {
        return true;
    }
    if (a.kind != b.kind) {
        // MouseButton(Left) overlaps Key(LButton)
        if (a.kind == InputBindingKind::MouseButton && b.kind == InputBindingKind::Key) {
            return ToKeyCode(a.mouseButton) == b.keys[0] && a.modifiers == b.modifiers;
        }
        if (b.kind == InputBindingKind::MouseButton && a.kind == InputBindingKind::Key) {
            return ToKeyCode(b.mouseButton) == a.keys[0] && a.modifiers == b.modifiers;
        }
        return false;
    }
    switch (a.kind) {
        case InputBindingKind::Key:
            return a.keys[0] == b.keys[0] && a.modifiers == b.modifiers;
        case InputBindingKind::MouseButton:
            return a.mouseButton == b.mouseButton && a.modifiers == b.modifiers;
        case InputBindingKind::KeyChord: {
            const bool samePair = (a.keys[0] == b.keys[0] && a.keys[1] == b.keys[1]) ||
                                  (a.keys[0] == b.keys[1] && a.keys[1] == b.keys[0]);
            return samePair && a.modifiers == b.modifiers;
        }
        case InputBindingKind::GamepadButton:
            return a.gamepadButtons[0] == b.gamepadButtons[0];
        case InputBindingKind::GamepadAxis1D:
            return a.gamepadAxes[0] == b.gamepadAxes[0];
        case InputBindingKind::GamepadChord:
            return (a.gamepadButtons[0] == b.gamepadButtons[0] && a.gamepadButtons[1] == b.gamepadButtons[1]) ||
                   (a.gamepadButtons[0] == b.gamepadButtons[1] && a.gamepadButtons[1] == b.gamepadButtons[0]);
        case InputBindingKind::MouseDeltaX:
        case InputBindingKind::MouseDeltaY:
        case InputBindingKind::MouseDelta2D:
        case InputBindingKind::MouseWheel:
            return true;
        case InputBindingKind::Composite1DKeys:
            return a.keys[0] == b.keys[0] || a.keys[1] == b.keys[1] || a.keys[0] == b.keys[1] || a.keys[1] == b.keys[0];
        case InputBindingKind::Composite1DGamepad:
            return a.gamepadButtons[0] == b.gamepadButtons[0] || a.gamepadButtons[1] == b.gamepadButtons[1] ||
                   a.gamepadButtons[0] == b.gamepadButtons[1] || a.gamepadButtons[1] == b.gamepadButtons[0];
        case InputBindingKind::GamepadStick2D:
            return a.gamepadAxes[0] == b.gamepadAxes[0] || a.gamepadAxes[1] == b.gamepadAxes[1] ||
                   a.gamepadAxes[0] == b.gamepadAxes[1] || a.gamepadAxes[1] == b.gamepadAxes[0];
        case InputBindingKind::Composite2DKeys:
            for (const KeyCode x : a.keys) {
                for (const KeyCode y : b.keys) {
                    if (x != KeyCode::Unknown && x == y) {
                        return true;
                    }
                }
            }
            return false;
        case InputBindingKind::Composite2DGamepad:
            for (const GamepadButton x : a.gamepadButtons) {
                for (const GamepadButton y : b.gamepadButtons) {
                    if (x == y) {
                        return true;
                    }
                }
            }
            return false;
        case InputBindingKind::None:
            return false;
    }
    return false;
}

// =============================================================================
// InputAction
// =============================================================================

InputAction::InputAction(std::string_view name, ActionKind kind) noexcept : _id(name), _name(name), _kind(kind) {}

auto InputAction::Bind(const InputBinding& binding) -> InputAction& {
    _bindings.push_back(binding);
    _defaultBindings = _bindings;
    return *this;
}

auto InputAction::SetKind(ActionKind kind) noexcept -> InputAction& {
    _kind = kind;
    return *this;
}

auto InputAction::SetClampUnitCircle(bool clamp) noexcept -> InputAction& {
    _clampUnitCircle = clamp;
    return *this;
}

auto InputAction::SetActuationThreshold(float threshold) noexcept -> InputAction& {
    _actuationThreshold = std::clamp(threshold, 0.01f, 1.0f);
    return *this;
}

void InputAction::ClearBindings() noexcept {
    _bindings.clear();
}

void InputAction::SnapshotDefaults() {
    _defaultBindings = _bindings;
}

void InputAction::ResetToDefaults() {
    _bindings = _defaultBindings;
}

auto InputAction::Rebind(size_t slotIndex, const InputBinding& binding) -> bool {
    if (slotIndex >= _bindings.size()) {
        return false;
    }
    _bindings[slotIndex] = binding;
    return true;
}

void InputAction::AppendBinding(const InputBinding& binding) {
    _bindings.push_back(binding);
}

void InputAction::ReplaceBindings(std::span<const InputBinding> bindings) {
    _bindings.assign(bindings.begin(), bindings.end());
}

auto InputAction::RemoveBinding(size_t slotIndex) -> bool {
    if (slotIndex >= _bindings.size()) {
        return false;
    }
    _bindings.erase(_bindings.begin() + static_cast<std::ptrdiff_t>(slotIndex));
    return true;
}

// =============================================================================
// InputActionMap
// =============================================================================

InputActionMap::InputActionMap(std::string_view name, int32_t priority) noexcept
    : _id(Hash64(name)), _name(name), _priority(priority) {}

auto InputActionMap::AddAction(std::string_view name, ActionKind kind) -> InputAction& {
    const ActionID id(name);
    for (InputAction& existing : _actions) {
        if (existing.Id() == id) {
            return existing;
        }
    }
    _actions.emplace_back(name, kind);
    return _actions.back();
}

auto InputActionMap::FindAction(ActionID id) noexcept -> Optional<InputAction&> {
    for (InputAction& action : _actions) {
        if (action.Id() == id) {
            return action;
        }
    }
    return {};
}

auto InputActionMap::FindAction(ActionID id) const noexcept -> Optional<const InputAction&> {
    for (const InputAction& action : _actions) {
        if (action.Id() == id) {
            return action;
        }
    }
    return {};
}

void InputActionMap::SnapshotDefaults() {
    for (InputAction& action : _actions) {
        action.SnapshotDefaults();
    }
}

void InputActionMap::ResetToDefaults() {
    for (InputAction& action : _actions) {
        action.ResetToDefaults();
    }
}

// =============================================================================
// ActionMapStore
// =============================================================================

auto ActionMapStore::CreateActionMap(std::string_view name, int32_t priority) -> InputActionMap& {
    const uint64_t id = Hash64(name);
    for (InputActionMap& existing : _maps) {
        if (existing.Id() == id) {
            existing.SetPriority(priority);
            return existing;
        }
    }
    _maps.emplace_back(name, priority);
    return _maps.back();
}

auto ActionMapStore::RemoveActionMap(std::string_view name) -> bool {
    const uint64_t id = Hash64(name);
    for (auto it = _maps.begin(); it != _maps.end(); ++it) {
        if (it->Id() == id) {
            _maps.erase(it);
            return true;
        }
    }
    return false;
}

auto ActionMapStore::FindActionMap(std::string_view name) noexcept -> Optional<InputActionMap&> {
    const uint64_t id = Hash64(name);
    for (InputActionMap& map : _maps) {
        if (map.Id() == id) {
            return map;
        }
    }
    return {};
}

auto ActionMapStore::FindActionMap(std::string_view name) const noexcept -> Optional<const InputActionMap&> {
    const uint64_t id = Hash64(name);
    for (const InputActionMap& map : _maps) {
        if (map.Id() == id) {
            return map;
        }
    }
    return {};
}

auto ActionMapStore::SetActionMapEnabled(std::string_view name, bool enabled) noexcept -> bool {
    if (auto map = FindActionMap(name)) {
        map->SetEnabled(enabled);
        return true;
    }
    return false;
}

auto ActionMapStore::SetActionMapEnabledForSeat(std::string_view name, PlayerSeat seat, bool enabled) noexcept -> bool {
    if (auto map = FindActionMap(name)) {
        map->SetEnabledForSeat(seat, enabled);
        return true;
    }
    return false;
}

auto ActionMapStore::Rebind(std::string_view mapName, std::string_view actionName, size_t slotIndex, const InputBinding& binding) -> bool {
    if (auto map = FindActionMap(mapName)) {
        if (auto action = map->FindAction(actionName)) {
            return action->Rebind(slotIndex, binding);
        }
    }
    return false;
}

auto ActionMapStore::AddBinding(std::string_view mapName, std::string_view actionName, const InputBinding& binding) -> bool {
    if (auto map = FindActionMap(mapName)) {
        if (auto action = map->FindAction(actionName)) {
            action->AppendBinding(binding);
            return true;
        }
    }
    return false;
}

auto ActionMapStore::ClearBindings(std::string_view mapName, std::string_view actionName) -> bool {
    if (auto map = FindActionMap(mapName)) {
        if (auto action = map->FindAction(actionName)) {
            action->ClearBindings();
            return true;
        }
    }
    return false;
}

void ActionMapStore::SnapshotAllDefaults() {
    for (InputActionMap& map : _maps) {
        map.SnapshotDefaults();
    }
}

auto ActionMapStore::ResetActionMapToDefaults(std::string_view mapName) -> bool {
    if (auto map = FindActionMap(mapName)) {
        map->ResetToDefaults();
        return true;
    }
    return false;
}

void ActionMapStore::ResetAllToDefaults() {
    for (InputActionMap& map : _maps) {
        map.ResetToDefaults();
    }
}

void ActionMapStore::ApplyParsedMaps(std::span<InputActionMap> parsedMaps) {
    for (InputActionMap& parsed : parsedMaps) {
        if (auto existing = FindActionMap(parsed.Name())) {
            existing->SetPriority(parsed.Priority());
            existing->SetEnabled(parsed.Enabled());
            existing->SetBlocksLowerPriority(parsed.BlocksLowerPriority());
            existing->SetConsumePhysicalInputs(parsed.ConsumePhysicalInputs());
            for (const InputAction& parsedAct : parsed.Actions()) {
                const bool   hadAction = static_cast<bool>(existing->FindAction(parsedAct.Id()));
                InputAction& target    = existing->AddAction(parsedAct.Name(), parsedAct.Kind());
                target.SetKind(parsedAct.Kind());
                target.SetClampUnitCircle(parsedAct.ClampUnitCircle());
                target.SetActuationThreshold(parsedAct.ActuationThreshold());
                target.ReplaceBindings(parsedAct.Bindings());
                if (!hadAction) {
                    target.SnapshotDefaults();
                }
            }
        } else {
            parsed.SnapshotDefaults();
            _maps.push_back(std::move(parsed));
        }
    }
}

auto ActionMapStore::FindConflictingActions(std::string_view mapName, const InputBinding& candidate, std::string_view ignoreAction) const
    -> std::vector<ActionID> {
    std::vector<ActionID> conflicts;
    const auto            map = FindActionMap(mapName);
    if (!map) {
        return conflicts;
    }
    const ActionID ignoredID(ignoreAction);
    for (const InputAction& action : map->Actions()) {
        if (ignoredID.IsValid() && action.Id() == ignoredID) {
            continue;
        }
        for (const InputBinding& existing : action.Bindings()) {
            if (BindingsOverlapPhysically(existing, candidate)) {
                conflicts.push_back(action.Id());
                break;
            }
        }
    }
    return conflicts;
}

auto ActionMapStore::ConfigureActionMap(const ActionMapConfig& config) noexcept -> bool {
    const std::string_view mapName {config.name.c_str(), config.name.size()};
    if (mapName.empty()) {
        return false;
    }
    InputActionMap& map = CreateActionMap(mapName, config.priority);
    map.SetEnabled(config.enabled);
    map.SetSeatMask(config.seatMask);
    map.SetBlocksLowerPriority(config.blocksLowerPriority);
    map.SetConsumePhysicalInputs(config.consumePhysicalInputs);
    return true;
}

auto ActionMapStore::ConfigureActionMap(const ActionMapSpec& spec) noexcept -> bool {
    if (!ConfigureActionMap(spec.map)) {
        return false;
    }
    if (spec.actions.size() > 0U && spec.actions.data() == nullptr) {
        return false;
    }
    for (const ActionDef& action : std::span<const ActionDef> {spec.actions.data(), spec.actions.size()}) {
        ConfigureAction(action.ToConfig(spec.map.name));
    }
    return true;
}

auto ActionMapStore::ConfigureAction(const ActionConfig& config) noexcept -> ActionID {
    const std::string_view mapName {config.mapName.c_str(), config.mapName.size()};
    const std::string_view actionName {config.actionName.c_str(), config.actionName.size()};
    if (mapName.empty() || actionName.empty()) {
        return ActionID {};
    }
    if (config.bindings.size() > 0U && config.bindings.data() == nullptr) {
        return ActionID {};
    }
    auto            existing = FindActionMap(mapName);
    InputActionMap& map      = existing ? *existing : CreateActionMap(mapName);
    InputAction&    action   = map.AddAction(actionName, config.kind);
    action.SetKind(config.kind);
    action.SetClampUnitCircle(config.clampUnitCircle);
    action.SetActuationThreshold(config.actuationThreshold);
    const std::span<const InputBinding> bindings {config.bindings.data(), config.bindings.size()};
    if (config.replaceBindings) {
        action.ReplaceBindings(bindings);
    } else {
        for (const InputBinding& binding : bindings) {
            action.AppendBinding(binding);
        }
    }
    action.SnapshotDefaults();
    return action.Id();
}

auto ActionMapStore::BindAction(std::string_view mapName, ActionID action, const InputBinding& binding) noexcept -> bool {
    auto map = FindActionMap(mapName);
    if (!map) return false;
    auto target = map->FindAction(action);
    if (!target) return false;
    target->AppendBinding(binding);
    return true;
}

auto ActionMapStore::RebindAction(std::string_view mapName, ActionID action, size_t slotIndex, const InputBinding& binding) noexcept -> bool {
    auto map = FindActionMap(mapName);
    if (!map) return false;
    auto target = map->FindAction(action);
    return static_cast<bool>(target) && target->Rebind(slotIndex, binding);
}

auto ActionMapStore::ClearActionBindings(std::string_view mapName, ActionID action) noexcept -> bool {
    auto map = FindActionMap(mapName);
    if (!map) return false;
    auto target = map->FindAction(action);
    if (!target) return false;
    target->ClearBindings();
    return true;
}

auto ActionMapStore::RemoveActionBinding(std::string_view mapName, ActionID action, size_t slotIndex) noexcept -> bool {
    auto map = FindActionMap(mapName);
    if (!map) return false;
    auto target = map->FindAction(action);
    return static_cast<bool>(target) && target->RemoveBinding(slotIndex);
}

auto ActionMapStore::HasActionMap(std::string_view mapName) const noexcept -> bool {
    return static_cast<bool>(FindActionMap(mapName));
}

auto ActionMapStore::IsActionMapEnabled(std::string_view mapName) const noexcept -> bool {
    const auto found = FindActionMap(mapName);
    return static_cast<bool>(found) && found->Enabled();
}

} // namespace ZHLN
