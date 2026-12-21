// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Core/Hash.hpp>
#include <Zahlen/Core/Optional.hpp>
#include <Zahlen/Core/String.hpp>
#include <Zahlen/Input/ActionValues.hpp>
#include <Zahlen/Input/Input.hpp>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace ZHLN {

class InputAction {
  public:
    InputAction(std::string_view name, ActionKind kind) noexcept;

    auto Bind(const InputBinding& binding) -> InputAction&;
    auto SetKind(ActionKind kind) noexcept -> InputAction&;
    auto SetClampUnitCircle(bool clamp) noexcept -> InputAction&;
    auto SetActuationThreshold(float threshold) noexcept -> InputAction&;
    void ClearBindings() noexcept;
    void SnapshotDefaults();
    void ResetToDefaults();

    [[nodiscard]] auto Id() const noexcept -> ActionID {
        return _id;
    }
    [[nodiscard]] auto Name() const noexcept -> std::string_view {
        return _name;
    }
    [[nodiscard]] auto Kind() const noexcept -> ActionKind {
        return _kind;
    }
    [[nodiscard]] auto ClampUnitCircle() const noexcept -> bool {
        return _clampUnitCircle;
    }
    [[nodiscard]] auto ActuationThreshold() const noexcept -> float {
        return _actuationThreshold;
    }
    [[nodiscard]] auto Bindings() const noexcept -> std::span<const InputBinding> {
        return _bindings;
    }
    [[nodiscard]] auto MutableBindings() noexcept -> std::span<InputBinding> {
        return _bindings;
    }

    auto Rebind(size_t slotIndex, const InputBinding& binding) -> bool;
    void AppendBinding(const InputBinding& binding);
    auto ReplaceBindings(std::span<const InputBinding> bindings) -> void;
    auto RemoveBinding(size_t slotIndex) -> bool;

  private:
    ActionID                  _id {};
    String64                  _name {};
    ActionKind                _kind               = ActionKind::Digital;
    bool                      _clampUnitCircle    = true;
    float                     _actuationThreshold = 0.50f;
    std::vector<InputBinding> _bindings;
    std::vector<InputBinding> _defaultBindings;
};

class InputActionMap {
  public:
    static constexpr SeatMask kAllSeatsMask = SeatMask::All();

    InputActionMap(std::string_view name, int32_t priority = 0) noexcept;

    auto AddAction(std::string_view name, ActionKind kind = ActionKind::Digital) -> InputAction&;
    [[nodiscard]] auto FindAction(ActionID id) noexcept -> Optional<InputAction&>;
    [[nodiscard]] auto FindAction(ActionID id) const noexcept -> Optional<const InputAction&>;

    void SnapshotDefaults();
    void ResetToDefaults();

    [[nodiscard]] auto Name() const noexcept -> std::string_view {
        return _name;
    }
    [[nodiscard]] auto Id() const noexcept -> uint64_t {
        return _id;
    }
    [[nodiscard]] auto Priority() const noexcept -> int32_t {
        return _priority;
    }
    void SetPriority(int32_t priority) noexcept {
        _priority = priority;
    }

    [[nodiscard]] auto Enabled() const noexcept -> bool {
        return _enabled;
    }
    void SetEnabled(bool enabled) noexcept {
        _enabled = enabled;
    }

    [[nodiscard]] auto EnabledForSeat(PlayerSeat seat) const noexcept -> bool {
        return _enabled && _seatMask.Contains(seat);
    }
    void SetEnabledForSeat(PlayerSeat seat, bool enabled) noexcept {
        if (!seat.IsValid()) {
            return;
        }
        if (enabled) {
            _seatMask.Set(seat);
        } else {
            _seatMask.Clear(seat);
        }
    }
    [[nodiscard]] auto seatMask() const noexcept -> SeatMask {
        return _seatMask;
    }
    void SetSeatMask(SeatMask mask) noexcept {
        _seatMask = SeatMask {static_cast<uint8_t>(mask.bits & kAllSeatsMask.bits)};
    }

    [[nodiscard]] auto BlocksLowerPriority() const noexcept -> bool {
        return _blocksLowerPriority;
    }
    void SetBlocksLowerPriority(bool blocks) noexcept {
        _blocksLowerPriority = blocks;
    }

    [[nodiscard]] auto ConsumePhysicalInputs() const noexcept -> bool {
        return _consumePhysicalInputs;
    }
    void SetConsumePhysicalInputs(bool consume) noexcept {
        _consumePhysicalInputs = consume;
    }

    [[nodiscard]] auto Actions() const noexcept -> std::span<const InputAction> {
        return _actions;
    }
    [[nodiscard]] auto MutableActions() noexcept -> std::span<InputAction> {
        return _actions;
    }

  private:
    uint64_t                 _id                    = 0;
    String64                 _name {};
    int32_t                  _priority              = 0;
    SeatMask                 _seatMask              = kAllSeatsMask;
    bool                     _enabled               = true;
    bool                     _blocksLowerPriority   = false;
    bool                     _consumePhysicalInputs = true;
    std::vector<InputAction> _actions;
};

[[nodiscard]] auto BindingsOverlapPhysically(const InputBinding& a, const InputBinding& b) noexcept -> bool;

class ActionMapStore {
  public:
    ActionMapStore()  = default;
    ~ActionMapStore() = default;

    ActionMapStore(const ActionMapStore&)                        = delete;
    auto operator=(const ActionMapStore&) -> ActionMapStore&     = delete;
    ActionMapStore(ActionMapStore&&) noexcept                    = default;
    auto operator=(ActionMapStore&&) noexcept -> ActionMapStore& = default;

    auto CreateActionMap(std::string_view name, int32_t priority = 0) -> InputActionMap&;
    auto ConfigureActionMap(const ActionMapConfig& config) noexcept -> bool;
    auto ConfigureActionMap(const ActionMapSpec& spec) noexcept -> bool;
    auto ConfigureAction(const ActionConfig& config) noexcept -> ActionID;
    auto BindAction(std::string_view mapName, ActionID action, const InputBinding& binding) noexcept -> bool;
    auto RebindAction(std::string_view mapName, ActionID action, size_t slotIndex, const InputBinding& binding) noexcept -> bool;
    auto ClearActionBindings(std::string_view mapName, ActionID action) noexcept -> bool;
    auto RemoveActionBinding(std::string_view mapName, ActionID action, size_t slotIndex) noexcept -> bool;
    [[nodiscard]] auto HasActionMap(std::string_view mapName) const noexcept -> bool;
    [[nodiscard]] auto IsActionMapEnabled(std::string_view mapName) const noexcept -> bool;
    auto RemoveActionMap(std::string_view name) -> bool;
    [[nodiscard]] auto FindActionMap(std::string_view name) noexcept -> Optional<InputActionMap&>;
    [[nodiscard]] auto FindActionMap(std::string_view name) const noexcept -> Optional<const InputActionMap&>;
    [[nodiscard]] auto ActionMaps() const noexcept -> std::span<const InputActionMap> {
        return _maps;
    }
    [[nodiscard]] auto MutableActionMaps() noexcept -> std::span<InputActionMap> {
        return _maps;
    }

    auto SetActionMapEnabled(std::string_view name, bool enabled) noexcept -> bool;
    auto SetActionMapEnabledForSeat(std::string_view name, PlayerSeat seat, bool enabled) noexcept -> bool;

    auto Rebind(std::string_view mapName, std::string_view actionName, size_t slotIndex, const InputBinding& binding) -> bool;
    auto AddBinding(std::string_view mapName, std::string_view actionName, const InputBinding& binding) -> bool;
    auto ClearBindings(std::string_view mapName, std::string_view actionName) -> bool;
    void SnapshotAllDefaults();
    auto ResetActionMapToDefaults(std::string_view mapName) -> bool;
    void ResetAllToDefaults();

    // Applies parsed maps onto existing maps (preserving default snapshots if
    // already authored) or appends new ones.
    void ApplyParsedMaps(std::span<InputActionMap> parsedMaps);

    [[nodiscard]] auto
        FindConflictingActions(std::string_view mapName, const InputBinding& candidate, std::string_view ignoreAction = {}) const
        -> std::vector<ActionID>;

  private:
    std::vector<InputActionMap> _maps;
};

} // namespace ZHLN
