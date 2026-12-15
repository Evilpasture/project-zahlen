// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/IActionContext.hpp
//
// Input as the COM API sees it: action-map setup, virtual actions and physical
// state out. Extensible configuration descriptors (ActionMapConfig,
// ActionConfig, InputRoutingConfig) travel via reflected ChainInNode lists so
// future input options extend by chaining rather than changing vtable slots,
// while fixed-arity operations (AddBinding, RebindAction, BindSeatDevice) take
// direct value parameters.
//
// What is NOT here, and will not be: BeginFrame / RefreshActions /
// EvaluateFrame, and every Inject*. Device events arrive from the PlatformHost
// during IEngine::ProcessEvents(), and evaluation happens inside IEngine::Tick().
// A host that wants input to happen must run the frame, not poke the router --
// otherwise the two entry points race and the order of a frame is a property of
// the host instead of the engine.

#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Core/COM/ArrayView.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Core/Reflection/Annotations.hpp>
#include <Zahlen/Core/Reflection/Class.hpp>
#include <Zahlen/Core/Reflection/Structs.hpp>
#include <Zahlen/COM/IActionReader.hpp>
#include <Zahlen/Input/ActionValues.hpp>
#include <Zahlen/Input/Input.hpp>

#include <array>
#include <concepts>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>

namespace ZHLN {

namespace TemplatedDetail {

template <typename T>
struct BindAnnotationTraits {
    static constexpr bool kIsBind = false;
};

template <InputBinding... Bs>
struct BindAnnotationTraits<Bind<Bs...>> {
    static constexpr bool kIsBind = true;
    static constexpr bool kClamp  = true;

    [[nodiscard]] static consteval auto Bindings() noexcept -> COM::Span<const InputBinding> {
        if constexpr (sizeof...(Bs) == 0) {
            return {};
        } else {
            return {Bind<Bs...>::kBindings.data(), Bind<Bs...>::kBindings.size()};
        }
    }
};

template <InputBinding... Bs>
struct BindAnnotationTraits<BindDelta<Bs...>> {
    static constexpr bool kIsBind = true;
    static constexpr bool kClamp  = false;

    [[nodiscard]] static consteval auto Bindings() noexcept -> COM::Span<const InputBinding> {
        if constexpr (sizeof...(Bs) == 0) {
            return {};
        } else {
            return {BindDelta<Bs...>::kBindings.data(), BindDelta<Bs...>::kBindings.size()};
        }
    }
};

template <typename FieldT>
inline constexpr bool kIsActionFieldType =
    std::same_as<std::remove_cvref_t<FieldT>, ActionState> ||
    std::same_as<std::remove_cvref_t<FieldT>, bool> ||
    std::same_as<std::remove_cvref_t<FieldT>, float> ||
    std::same_as<std::remove_cvref_t<FieldT>, Axis2DValue>;

template <typename FieldT>
[[nodiscard]] consteval auto ActionKindForField() noexcept -> ActionKind {
    using F = std::remove_cvref_t<FieldT>;
    if constexpr (std::same_as<F, ActionState> || std::same_as<F, bool>) {
        return ActionKind::Digital;
    } else if constexpr (std::same_as<F, float>) {
        return ActionKind::Axis1D;
    } else if constexpr (std::same_as<F, Axis2DValue>) {
        return ActionKind::Axis2D;
    } else {
        static_assert(!std::same_as<F, F>, "Unsupported action input field type; expected ActionState, bool, float, or Axis2DValue");
        return ActionKind::Digital;
    }
}

[[nodiscard]] consteval auto InferActionKindFromBindings(COM::Span<const InputBinding> bindings) noexcept -> ActionKind {
    ActionKind kind = ActionKind::Digital;
    for (std::size_t i = 0; i < bindings.size; ++i) {
        switch (bindings.data[i].kind) {
            case InputBindingKind::Composite2DKeys:
            case InputBindingKind::Composite2DGamepad:
            case InputBindingKind::GamepadStick2D:
            case InputBindingKind::MouseDelta2D:
                return ActionKind::Axis2D;
            case InputBindingKind::Composite1DKeys:
            case InputBindingKind::Composite1DGamepad:
            case InputBindingKind::MouseDeltaX:
            case InputBindingKind::MouseDeltaY:
            case InputBindingKind::MouseWheel:
            case InputBindingKind::GamepadAxis1D:
                kind = ActionKind::Axis1D;
                break;
            default:
                break;
        }
    }
    return kind;
}

template <typename FieldT>
constexpr void AssignActionField(FieldT& field, const ActionState& state) noexcept {
    using F = std::remove_cvref_t<FieldT>;
    if constexpr (std::same_as<F, ActionState>) {
        field = state;
    } else if constexpr (std::same_as<F, bool>) {
        field = state.Down();
    } else if constexpr (std::same_as<F, float>) {
        field = state.Value1D();
    } else if constexpr (std::same_as<F, Axis2DValue>) {
        field = state.Value2D();
    } else {
        static_assert(!std::same_as<F, F>, "Unsupported field type in Read<T>(); expected ActionState, bool, float, or Axis2DValue");
    }
}

template <auto Member>
[[nodiscard]] consteval auto BindAnnotationCount() noexcept -> std::size_t {
    std::size_t count = 0;
    Reflect::ForEachAnnotationType<Member>([&]<typename Ann>() {
        if constexpr (BindAnnotationTraits<Ann>::kIsBind) {
            ++count;
        }
    });
    return count;
}

template <auto Member>
[[nodiscard]] consteval auto ExtractMemberActionDef() noexcept -> ActionDef {
    static_assert(BindAnnotationCount<Member>() <= 1,
                  "An action input field may carry at most one Bind or BindDelta annotation.");
    using FieldT = std::remove_cvref_t<Reflect::MemberType<Member>>;
    ActionDef def {};
    def.kind            = ActionKindForField<FieldT>();
    def.clampUnitCircle = true;
    Reflect::ForEachAnnotationType<Member>([&]<typename Ann>() {
        using Traits = BindAnnotationTraits<Ann>;
        if constexpr (Traits::kIsBind) {
            def.clampUnitCircle = Traits::kClamp;
            def.bindings        = Traits::Bindings();
            if constexpr (std::same_as<FieldT, ActionState>) {
                def.kind = InferActionKindFromBindings(def.bindings);
            }
        }
    });
    return def;
}

template <typename T, typename Reader>
[[nodiscard]] inline auto ReadActionStruct(const Reader& reader, std::string_view mapName) noexcept -> T {
    T out {};
    Reflect::ForEachFieldWithName(out, [&](std::string_view fieldName, auto& field) noexcept {
        const String64 fullName = ActionNameFromField(mapName, fieldName);
        AssignActionField(field, reader.Action(ActionID(std::string_view(fullName))));
    });
    return out;
}

template <typename T, typename Reader>
    requires HasStaticActionMapName<T>
[[nodiscard]] inline auto ReadActionStruct(const Reader& reader) noexcept -> T {
    T out {};
    Reflect::ForEachDataMember<T>([&]<auto member>() noexcept {
        constexpr String64 fullName = ActionNameFromField(T::kActionMap, Reflect::MemberName<member>());
        constexpr ActionID id(std::string_view(fullName.data(), fullName.size()));
        AssignActionField(Reflect::MemberValue<member>(out), reader.Action(id));
    });
    return out;
}

template <typename T>
[[nodiscard]] consteval auto IsActionInputStruct() noexcept -> bool {
    using U = std::remove_cvref_t<T>;
    if constexpr (!std::is_class_v<U> || !std::is_aggregate_v<U> ||
                  std::same_as<U, ActionMapSpec> || std::same_as<U, ActionMapConfig> ||
                  std::same_as<U, ActionConfig> || std::same_as<U, ActionDef> ||
                  std::same_as<U, ActionState> || std::same_as<U, Axis2DValue> ||
                  std::same_as<U, InputBinding>) {
        return false;
    } else if constexpr (Reflect::FieldCount<U>() == 0) {
        return false;
    } else {
        bool valid = true;
        Reflect::ForEachDeclaredFieldType<U>([&]<typename Field>(std::string_view) consteval {
            if constexpr (!kIsActionFieldType<Field>) {
                valid = false;
            }
        });
        return valid;
    }
}

} // namespace TemplatedDetail

template <typename T>
concept ActionInputStruct = TemplatedDetail::IsActionInputStruct<T>();

static_assert(std::is_standard_layout_v<ActionID> && std::is_trivially_copyable_v<ActionID>);
static_assert(std::is_standard_layout_v<ActionState> && std::is_trivially_copyable_v<ActionState>);
static_assert(std::is_standard_layout_v<Axis2DValue> && std::is_trivially_copyable_v<Axis2DValue>);

struct IActionContext : IActionReader {
    // --- Action-map & binding setup -----------------------------------------

    // Creates or updates an action map. Supported nodes: ActionMapConfig, ActionMapSpec.
    virtual void ConfigureActionMap(const COM::ChainInNode* mapChain) noexcept = 0;
    virtual bool                       RemoveActionMap(COM::StringView mapName) noexcept = 0;
    [[nodiscard]] virtual bool         HasActionMap(COM::StringView mapName) const noexcept = 0;
    [[nodiscard]] virtual bool         IsActionMapEnabled(COM::StringView mapName) const noexcept = 0;
    virtual bool                       SetActionMapEnabled(COM::StringView mapName, bool enabled) noexcept = 0;
    virtual bool                       SetActionMapEnabledForSeat(COM::StringView mapName, PlayerSeat seat,
                                                                  bool enabled) noexcept = 0;

    // Creates or updates an action within a map (creating the map if needed).
    // Supported node: ActionConfig.
    virtual void ConfigureAction(const COM::ChainInNode* actionChain) noexcept = 0;

    // Appends or replaces a binding on an existing action.
    virtual void AddBinding(COM::StringView mapName, ActionID action, const InputBinding& binding) noexcept = 0;
    virtual void RebindAction(COM::StringView mapName, ActionID action, uint32_t slotIndex,
                              const InputBinding& binding) noexcept = 0;
    virtual bool         ClearBindings(COM::StringView mapName, ActionID action) noexcept = 0;

    virtual void SnapshotDefaults() noexcept = 0;
    virtual bool ResetActionMapToDefaults(COM::StringView mapName) noexcept = 0;
    virtual void ResetAllToDefaults() noexcept = 0;

    // Multi-seat routing configuration. Supported node: InputRoutingConfig.
    virtual void                               ConfigureRouting(const COM::ChainInNode* routingChain) noexcept = 0;
    [[nodiscard]] virtual InputRoutingConfig   GetRouting() const noexcept = 0;

    // --- Virtual actions ----------------------------------------------------

    // A zeroed state for an action no enabled map defines, which is the same
    // answer the facade gives: an unbound action is simply not actuated.
    // Seatless Action resolves to the active seat (see IActionReader).
    [[nodiscard]] virtual ActionState Action(ActionID id) const noexcept = 0;
    [[nodiscard]] virtual ActionState ActionForSeat(ActionID id, PlayerSeat seat) const noexcept = 0;

    // --- Physical state -----------------------------------------------------

    [[nodiscard]] virtual bool KeyDown(KeyCode key) const noexcept = 0;
    [[nodiscard]] virtual bool KeyPressed(KeyCode key) const noexcept = 0;
    [[nodiscard]] virtual bool KeyReleased(KeyCode key) const noexcept = 0;

    [[nodiscard]] virtual Axis2DValue MousePosition() const noexcept = 0;
    [[nodiscard]] virtual Axis2DValue MouseDelta() const noexcept = 0;
    [[nodiscard]] virtual float       MouseWheel() const noexcept = 0;

    [[nodiscard]] virtual InputDeviceKind LastActiveDevice() const noexcept = 0;

    // Seat-explicit physical queries.
    [[nodiscard]] virtual bool        KeyDownForSeat(KeyCode key, PlayerSeat seat) const noexcept = 0;
    [[nodiscard]] virtual bool        MouseButtonDownForSeat(MouseButton button, PlayerSeat seat) const noexcept = 0;
    [[nodiscard]] virtual Axis2DValue MouseDeltaForSeat(PlayerSeat seat) const noexcept = 0;
    [[nodiscard]] virtual float       MouseWheelForSeat(PlayerSeat seat) const noexcept = 0;

    [[nodiscard]] virtual uint32_t   ConnectedGamepadCount() const noexcept = 0;
    [[nodiscard]] virtual bool       GamepadConnected(GamepadSlot slot) const noexcept = 0;
    [[nodiscard]] virtual bool       GamepadButtonDown(GamepadSlot slot, GamepadButton button) const noexcept = 0;
    [[nodiscard]] virtual float      GamepadAxisValue(GamepadSlot slot, GamepadAxis axis) const noexcept = 0;
    [[nodiscard]] virtual PlayerSeat GamepadSeat(GamepadSlot slot) const noexcept = 0;
    virtual bool                     AssignGamepadToSeat(GamepadSlot slot, PlayerSeat seat) noexcept = 0;

    // Physical-state parity. These read devices even while UI owns capture.
    [[nodiscard]] virtual bool MouseButtonDown(MouseButton button) const noexcept = 0;
    [[nodiscard]] virtual bool MouseButtonPressed(MouseButton button) const noexcept = 0;
    [[nodiscard]] virtual bool MouseButtonReleased(MouseButton button) const noexcept = 0;
    [[nodiscard]] virtual KeyModifiers Modifiers() const noexcept = 0;
    [[nodiscard]] virtual bool HasModifiers(KeyModifiers required, bool exact) const noexcept = 0;
    [[nodiscard]] virtual bool GamepadButtonPressed(GamepadSlot slot, GamepadButton button) const noexcept = 0;
    [[nodiscard]] virtual bool GamepadButtonReleased(GamepadSlot slot, GamepadButton button) const noexcept = 0;
    [[nodiscard]] virtual StickSample GamepadLeftStick(GamepadSlot slot) const noexcept = 0;
    [[nodiscard]] virtual StickSample GamepadRightStick(GamepadSlot slot) const noexcept = 0;
    [[nodiscard]] virtual float GamepadLeftTrigger(GamepadSlot slot) const noexcept = 0;
    [[nodiscard]] virtual float GamepadRightTrigger(GamepadSlot slot) const noexcept = 0;

    virtual bool SetGamepadRumble(GamepadSlot slot, const GamepadRumble& rumble) noexcept = 0;
    virtual uint32_t RumbleSeat(PlayerSeat seat, const GamepadRumble& rumble) noexcept = 0;
    virtual void StopRumble(GamepadSlot slot) noexcept = 0;
    virtual void StopAllRumble() noexcept = 0;

    virtual void BeginBindingCapture(PlayerSeat seat, bool captureAxes, KeyCode cancelKey) noexcept = 0;
    virtual void CancelBindingCapture() noexcept = 0;
    [[nodiscard]] virtual COM::Option<InputBinding> TakeCapturedBinding() noexcept = 0;
    [[nodiscard]] virtual BindingCaptureStatus CaptureStatus() const noexcept = 0;

    // Exact serialized UTF-8 bytes (no trailing NUL) returned as a refcounted
    // array view owned by the engine DSO.
    [[nodiscard]] virtual COM::IArrayView<char>* ExportBindings() const noexcept = 0;

    [[nodiscard]] auto SerializeBindingsView() const noexcept -> COM::Ref<COM::IArrayView<char>> {
        return COM::AdoptArrayView<char>(ExportBindings());
    }

    [[nodiscard]] auto SerializeBindings() const -> std::string {
        return COM::CollectStringView(ExportBindings());
    }
    virtual COM::Result<void, InputBindingParseError> DeserializeBindings(COM::StringView text) noexcept = 0;

    // --- Inline bridge: compiled in the consumer's TU, never on the wire -----

    void ConfigureActionMap(const ActionMapConfig& config) noexcept {
        ConfigureActionMap(COM::InChain(config));
    }

    void ConfigureActionMap(const ActionMapSpec& spec) noexcept {
        ConfigureActionMap(COM::InChain(spec));
    }

    void ConfigureActionMap(const ActionMapConfig& map, std::span<const ActionDef> actions) noexcept {
        ConfigureActionMap(ActionMapSpec {.map = map, .actions = actions});
    }

    // Reflected input-struct bridge: walks a plain aggregate whose fields are
    // ActionState / bool / float / Axis2DValue annotated with Bind<...> or
    // BindDelta<...>, builds stack ActionDefs ("<map>.<snake_case_field>"),
    // and dispatches one ActionMapSpec over COM with zero heap allocations.
    template <ActionInputStruct T>
    void ConfigureMap(const ActionMapConfig& map) noexcept {
        constexpr std::size_t         kCount = Reflect::FieldCount<T>();
        std::array<ActionDef, kCount> defs {};
        const std::string_view        mapName(map.name);
        std::size_t                   index = 0;
        Reflect::ForEachDataMember<T>([&]<auto member>() noexcept {
            constexpr std::string_view fieldName = Reflect::MemberName<member>();
            ActionDef                  def       = TemplatedDetail::ExtractMemberActionDef<member>();
            def.name                             = TemplatedDetail::ActionNameFromField(mapName, fieldName);
            defs[index++]                        = def;
        });
        ConfigureActionMap(ActionMapSpec {.map = map, .actions = defs});
    }

    template <ActionInputStruct T>
        requires TemplatedDetail::HasStaticActionMapName<T>
    void ConfigureMap() noexcept {
        if constexpr (requires { { T::kDefaultMap } -> std::convertible_to<ActionMapConfig>; }) {
            static_assert(
                std::string_view(T::kDefaultMap.name) == std::string_view(T::kActionMap),
                "T::kDefaultMap.name must match T::kActionMap"
            );
            ConfigureMap<T>(T::kDefaultMap);
        } else {
            ConfigureMap<T>(ActionMapConfig {.name = T::kActionMap});
        }
    }

    void ConfigureAction(const ActionConfig& config) noexcept {
        ConfigureAction(COM::InChain(config));
    }

    void ConfigureRouting(const InputRoutingConfig& config) noexcept {
        ConfigureRouting(COM::InChain(config));
    }

protected:
    ~IActionContext() = default;
};

inline auto IActionReader::Context() const noexcept -> const IActionContext& {
    return static_cast<const IActionContext&>(*this);
}

inline bool IActionReader::HasActionMap(COM::StringView name) const noexcept { return Context().HasActionMap(name); }
inline bool IActionReader::IsActionMapEnabled(COM::StringView name) const noexcept { return Context().IsActionMapEnabled(name); }
inline InputRoutingConfig IActionReader::GetRouting() const noexcept { return Context().GetRouting(); }
inline ActionState IActionReader::Action(ActionID id) const noexcept { return Context().Action(id); }
inline ActionState IActionReader::ActionForSeat(ActionID id, PlayerSeat seat) const noexcept { return Context().ActionForSeat(id, seat); }
inline InputDeviceKind IActionReader::LastActiveDevice() const noexcept { return Context().LastActiveDevice(); }
inline auto IActionReader::ForSeat(PlayerSeat seat) const noexcept -> SeatReader {
    return SeatReader {&Context(), seat};
}
inline ActionState SeatReader::Action(ActionID id) const noexcept { return _context->ActionForSeat(id, _seat); }

template <typename T>
[[nodiscard]] inline auto IActionReader::Read(std::string_view mapName) const noexcept -> T {
    return TemplatedDetail::ReadActionStruct<T>(*this, mapName);
}

template <typename T>
    requires TemplatedDetail::HasStaticActionMapName<T>
[[nodiscard]] inline auto IActionReader::Read() const noexcept -> T {
    return TemplatedDetail::ReadActionStruct<T>(*this);
}

template <typename T>
[[nodiscard]] inline auto SeatReader::Read(std::string_view mapName) const noexcept -> T {
    return TemplatedDetail::ReadActionStruct<T>(*this, mapName);
}

template <typename T>
    requires TemplatedDetail::HasStaticActionMapName<T>
[[nodiscard]] inline auto SeatReader::Read() const noexcept -> T {
    return TemplatedDetail::ReadActionStruct<T>(*this);
}

inline BindingCaptureStatus IActionReader::CaptureStatus() const noexcept { return Context().CaptureStatus(); }

static_assert(COM::AuditInterfaceABI<IActionContext>(), "IActionContext violates the COM ABI rules.");

} // namespace ZHLN

namespace ZHLN::COM {

template <>
struct InterfaceContract<IActionContext> {
    [[nodiscard]] static consteval auto Hash() noexcept -> uint64_t {
        return CombinedContractHash<
            IActionContext,
            IActionReader,
            IArrayView<char>>();
    }
};

} // namespace ZHLN::COM
