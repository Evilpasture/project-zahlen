// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/Input/ActionValues.hpp
//
// The virtual-input vocabulary: what an action is called, what state it is in,
// which physical input produces it, and the fixed-layout configuration nodes
// that set up action maps across the COM boundary. Split out of the router --
// naming an action or describing a binding should not require the router, its
// action-map storage or <vector> and <string>. The router's own header lives
// inside the engine (src/Engine/InputContext.hpp) and includes this file.
//
// Every type here is a fixed layout of scalars, which is what lets them cross
// the COM boundary. That is also why the capture/parse status enums below live
// here rather than next to the router: a caller reads them by value from
// Engine::Input(), and reading a status must not name the engine's storage.

#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/Core/Description.hpp>
#include <Zahlen/Core/EnumFlags.hpp>
#include <Zahlen/Core/ErrorEnum.hpp>
#include <Zahlen/Core/Hash.hpp>
#include <Zahlen/Core/String.hpp>
#include <Zahlen/Core/FixedArray.hpp>
#include <Zahlen/Input/Input.hpp>
#include <array>
#include <cmath>
#include <concepts>
#include <cstdint>
#include <string_view>
#include <type_traits>

namespace ZHLN {

struct ActionID {
    uint64_t value = 0;

    constexpr ActionID() noexcept = default;
    constexpr explicit ActionID(uint64_t rawHash) noexcept : value(rawHash) {}
    constexpr ActionID(std::string_view actionName) noexcept : value(actionName.empty() ? 0ULL : Hash64(actionName)) {}
    constexpr ActionID(const char* actionName) noexcept
        : value((actionName == nullptr || actionName[0] == '\0') ? 0ULL : Hash64(std::string_view(actionName))) {}

    [[nodiscard]] constexpr auto Valid() const noexcept -> bool {
        return value != 0;
    }

    [[nodiscard]] constexpr auto IsValid() const noexcept -> bool {
        return value != 0;
    }

    [[nodiscard]] constexpr explicit operator bool() const noexcept {
        return value != 0;
    }

    constexpr auto operator==(const ActionID&) const noexcept -> bool = default;
};

enum class ActionKind : uint8_t {
    Digital = 0,
    Axis1D  = 1,
    Axis2D  = 2,
};

struct Axis2DValue {
    float x = 0.0f;
    float y = 0.0f;

    [[nodiscard]] auto LengthSquared() const noexcept -> float {
        return (x * x) + (y * y);
    }

    [[nodiscard]] auto Length() const noexcept -> float {
        return std::sqrt(LengthSquared());
    }

    constexpr auto operator==(const Axis2DValue&) const noexcept -> bool = default;
};

struct ActionState {
    float           x            = 0.0f;
    float           y            = 0.0f;
    bool            down         = false;
    bool            pressed      = false;
    bool            held         = false;
    bool            released     = false;
    InputDeviceKind activeDevice = InputDeviceKind::KeyboardMouse;

    [[nodiscard]] constexpr auto Value1D() const noexcept -> float {
        return x;
    }

    [[nodiscard]] constexpr auto Value2D() const noexcept -> Axis2DValue {
        return Axis2DValue {.x = x, .y = y};
    }

    [[nodiscard]] constexpr auto Down() const noexcept -> bool {
        return down;
    }

    [[nodiscard]] constexpr auto Pressed() const noexcept -> bool {
        return pressed;
    }

    [[nodiscard]] constexpr auto Held() const noexcept -> bool {
        return held;
    }

    [[nodiscard]] constexpr auto Released() const noexcept -> bool {
        return released;
    }
};

enum class InputBindingKind : uint8_t {
    None = 0,
    Key,
    KeyChord,
    MouseButton,
    MouseDeltaX,
    MouseDeltaY,
    MouseDelta2D,
    MouseWheel,
    GamepadButton,
    GamepadChord,
    GamepadAxis1D,
    Composite1DKeys,
    Composite1DGamepad,
    Composite2DKeys,
    Composite2DGamepad,
    GamepadStick2D,
};

// Trivially copyable physical-to-virtual binding descriptor.
// Construct via the semantic static factories (`InputBinding::Key`, `WASD`, `LeftStick2D`, ...).
struct InputBinding {
    InputBindingKind             kind            = InputBindingKind::None;
    FixedArray<KeyCode, 4>       keys            = {KeyCode::Unknown, KeyCode::Unknown, KeyCode::Unknown, KeyCode::Unknown};
    MouseButton                  mouseButton     = MouseButton::Left;
    FixedArray<GamepadButton, 4> gamepadButtons  = {GamepadButton::South, GamepadButton::South, GamepadButton::South, GamepadButton::South};
    FixedArray<GamepadAxis, 2>   gamepadAxes     = {GamepadAxis::LeftX, GamepadAxis::LeftX};
    KeyModifiers                 modifiers       = KeyModifiers::None;
    bool                         strictModifiers = false;
    bool                         bypassUiCapture = false;
    float                        scaleX          = 1.0f;
    float                        scaleY          = 1.0f;
    float                        threshold       = 0.50f;

    [[nodiscard]] static constexpr auto Key(KeyCode key, KeyModifiers requiredMods = KeyModifiers::None, float scale = 1.0f) noexcept
        -> InputBinding {
        return InputBinding {
            .kind            = InputBindingKind::Key,
            .keys            = {key, KeyCode::Unknown, KeyCode::Unknown, KeyCode::Unknown},
            .modifiers       = requiredMods,
            .strictModifiers = (requiredMods != KeyModifiers::None),
            .scaleX          = scale,
        };
    }

    [[nodiscard]] static constexpr auto KeyChord(KeyCode first, KeyCode second, KeyModifiers requiredMods = KeyModifiers::None) noexcept
        -> InputBinding {
        return InputBinding {
            .kind            = InputBindingKind::KeyChord,
            .keys            = {first, second, KeyCode::Unknown, KeyCode::Unknown},
            .modifiers       = requiredMods,
            .strictModifiers = (requiredMods != KeyModifiers::None),
        };
    }

    [[nodiscard]] static constexpr auto Mouse(MouseButton button, KeyModifiers requiredMods = KeyModifiers::None) noexcept -> InputBinding {
        return InputBinding {
            .kind            = InputBindingKind::MouseButton,
            .mouseButton     = button,
            .modifiers       = requiredMods,
            .strictModifiers = (requiredMods != KeyModifiers::None),
        };
    }

    [[nodiscard]] static constexpr auto MouseDeltaX(float sensitivity = 1.0f) noexcept -> InputBinding {
        return InputBinding {.kind = InputBindingKind::MouseDeltaX, .scaleX = sensitivity};
    }

    [[nodiscard]] static constexpr auto MouseDeltaY(float sensitivity = 1.0f) noexcept -> InputBinding {
        return InputBinding {.kind = InputBindingKind::MouseDeltaY, .scaleX = sensitivity};
    }

    [[nodiscard]] static constexpr auto MouseDelta2D(float sensitivityX = 1.0f, float sensitivityY = 1.0f) noexcept -> InputBinding {
        return InputBinding {.kind = InputBindingKind::MouseDelta2D, .scaleX = sensitivityX, .scaleY = sensitivityY};
    }

    [[nodiscard]] static constexpr auto MouseWheel(float scale = 1.0f) noexcept -> InputBinding {
        return InputBinding {.kind = InputBindingKind::MouseWheel, .scaleX = scale};
    }

    [[nodiscard]] static constexpr auto GamepadBtn(GamepadButton button, float scale = 1.0f) noexcept -> InputBinding {
        return InputBinding {
            .kind           = InputBindingKind::GamepadButton,
            .gamepadButtons = {button, GamepadButton::South, GamepadButton::South, GamepadButton::South},
            .scaleX         = scale,
        };
    }

    [[nodiscard]] static constexpr auto GamepadChord(GamepadButton first, GamepadButton second) noexcept -> InputBinding {
        return InputBinding {
            .kind           = InputBindingKind::GamepadChord,
            .gamepadButtons = {first, second, GamepadButton::South, GamepadButton::South},
        };
    }

    [[nodiscard]] static constexpr auto GamepadAxis1D(GamepadAxis axis, float scale = 1.0f, float actuationThreshold = 0.50f) noexcept
        -> InputBinding {
        return InputBinding {
            .kind        = InputBindingKind::GamepadAxis1D,
            .gamepadAxes = {axis, GamepadAxis::LeftX},
            .scaleX      = scale,
            .threshold   = actuationThreshold,
        };
    }

    [[nodiscard]] static constexpr auto Composite1DKeys(KeyCode negative, KeyCode positive, float scale = 1.0f) noexcept -> InputBinding {
        return InputBinding {
            .kind   = InputBindingKind::Composite1DKeys,
            .keys   = {negative, positive, KeyCode::Unknown, KeyCode::Unknown},
            .scaleX = scale,
        };
    }

    [[nodiscard]] static constexpr auto Composite1DGamepad(GamepadButton negative, GamepadButton positive, float scale = 1.0f) noexcept
        -> InputBinding {
        return InputBinding {
            .kind           = InputBindingKind::Composite1DGamepad,
            .gamepadButtons = {negative, positive, GamepadButton::South, GamepadButton::South},
            .scaleX         = scale,
        };
    }

    [[nodiscard]] static constexpr auto Composite2DKeys(KeyCode up, KeyCode down, KeyCode left, KeyCode right, float scale = 1.0f) noexcept
        -> InputBinding {
        return InputBinding {
            .kind   = InputBindingKind::Composite2DKeys,
            .keys   = {up, down, left, right},
            .scaleX = scale,
            .scaleY = scale,
        };
    }

    [[nodiscard]] static constexpr auto WASD(float scale = 1.0f) noexcept -> InputBinding {
        return Composite2DKeys(KeyCode::W, KeyCode::S, KeyCode::A, KeyCode::D, scale);
    }

    [[nodiscard]] static constexpr auto ArrowKeys(float scale = 1.0f) noexcept -> InputBinding {
        return Composite2DKeys(KeyCode::Up, KeyCode::Down, KeyCode::Left, KeyCode::Right, scale);
    }

    [[nodiscard]] static constexpr auto
        Composite2DGamepad(GamepadButton up, GamepadButton down, GamepadButton left, GamepadButton right, float scale = 1.0f) noexcept
        -> InputBinding {
        return InputBinding {
            .kind           = InputBindingKind::Composite2DGamepad,
            .gamepadButtons = {up, down, left, right},
            .scaleX         = scale,
            .scaleY         = scale,
        };
    }

    [[nodiscard]] static constexpr auto DPad2D(float scale = 1.0f) noexcept -> InputBinding {
        return Composite2DGamepad(
            GamepadButton::DPadUp, GamepadButton::DPadDown, GamepadButton::DPadLeft, GamepadButton::DPadRight, scale
        );
    }

    [[nodiscard]] static constexpr auto
        GamepadStick2D(GamepadAxis xAxis, GamepadAxis yAxis, float scaleX = 1.0f, float scaleY = 1.0f) noexcept -> InputBinding {
        return InputBinding {
            .kind        = InputBindingKind::GamepadStick2D,
            .gamepadAxes = {xAxis, yAxis},
            .scaleX      = scaleX,
            .scaleY      = scaleY,
        };
    }

    [[nodiscard]] static constexpr auto LeftStick2D(float scaleX = 1.0f, float scaleY = 1.0f) noexcept -> InputBinding {
        return GamepadStick2D(GamepadAxis::LeftX, GamepadAxis::LeftY, scaleX, scaleY);
    }

    [[nodiscard]] static constexpr auto RightStick2D(float scaleX = 1.0f, float scaleY = 1.0f) noexcept -> InputBinding {
        return GamepadStick2D(GamepadAxis::RightX, GamepadAxis::RightY, scaleX, scaleY);
    }

    [[nodiscard]] constexpr auto WithBypassUiCapture(bool bypass = true) const noexcept -> InputBinding {
        InputBinding copy        = *this;
        copy.bypassUiCapture    = bypass;
        return copy;
    }

    [[nodiscard]] constexpr auto WithStrictModifiers(bool strict = true) const noexcept -> InputBinding {
        InputBinding copy    = *this;
        copy.strictModifiers = strict;
        return copy;
    }

    [[nodiscard]] constexpr auto Specificity() const noexcept -> uint32_t {
        uint32_t score = 1;
        if (kind == InputBindingKind::KeyChord || kind == InputBindingKind::GamepadChord) {
            score += 2;
        }
        for (const KeyModifiers bit : {KeyModifiers::Shift, KeyModifiers::Ctrl, KeyModifiers::Alt, KeyModifiers::Super}) {
            if (HasFlag(modifiers, bit)) {
                ++score;
            }
        }
        return score;
    }

    constexpr auto operator==(const InputBinding&) const noexcept -> bool = default;
};

// --- Chainable fixed-layout action map & routing descriptors -----------------

struct ActionMapConfig {
    String64 name {};
    int32_t  priority              = 0;
    SeatMask seatMask              = SeatMask::All();
    bool     enabled               = true;
    bool     blocksLowerPriority   = false;
    bool     consumePhysicalInputs = true;
};

struct ActionConfig {
    String64                      mapName {};
    String64                      actionName {};
    ActionKind                    kind               = ActionKind::Digital;
    float                         actuationThreshold = 0.50f;
    bool                          clampUnitCircle    = true;
    bool                          replaceBindings    = true;
    COM::Span<const InputBinding> bindings {};
};

struct ActionDef {
    String64                      name {};
    ActionKind                    kind               = ActionKind::Digital;
    float                         actuationThreshold = 0.50f;
    bool                          clampUnitCircle    = true;
    bool                          replaceBindings    = true;
    COM::Span<const InputBinding> bindings {};

    [[nodiscard]] static constexpr auto Digital(
        std::string_view name, COM::Span<const InputBinding> bindings = {},
        float actuationThreshold = 0.50f, bool replaceBindings = true
    ) noexcept -> ActionDef {
        return ActionDef {
            .name               = String64(name),
            .kind               = ActionKind::Digital,
            .actuationThreshold = actuationThreshold,
            .clampUnitCircle    = true,
            .replaceBindings    = replaceBindings,
            .bindings           = bindings,
        };
    }

    [[nodiscard]] static constexpr auto Axis1D(
        std::string_view name, COM::Span<const InputBinding> bindings = {}, bool clamp = true,
        float actuationThreshold = 0.50f, bool replaceBindings = true
    ) noexcept -> ActionDef {
        return ActionDef {
            .name               = String64(name),
            .kind               = ActionKind::Axis1D,
            .actuationThreshold = actuationThreshold,
            .clampUnitCircle    = clamp,
            .replaceBindings    = replaceBindings,
            .bindings           = bindings,
        };
    }

    [[nodiscard]] static constexpr auto Axis2D(
        std::string_view name, COM::Span<const InputBinding> bindings = {}, bool clamp = true,
        float actuationThreshold = 0.50f, bool replaceBindings = true
    ) noexcept -> ActionDef {
        return ActionDef {
            .name               = String64(name),
            .kind               = ActionKind::Axis2D,
            .actuationThreshold = actuationThreshold,
            .clampUnitCircle    = clamp,
            .replaceBindings    = replaceBindings,
            .bindings           = bindings,
        };
    }

    // Unclamped 2D delta action (e.g. mouse look deltas): preserves raw per-frame
    // displacement instead of normalizing magnitudes > 1.0 onto the unit circle.
    [[nodiscard]] static constexpr auto Delta2D(
        std::string_view name, COM::Span<const InputBinding> bindings = {},
        float actuationThreshold = 0.50f, bool replaceBindings = true
    ) noexcept -> ActionDef {
        return ActionDef {
            .name               = String64(name),
            .kind               = ActionKind::Axis2D,
            .actuationThreshold = actuationThreshold,
            .clampUnitCircle    = false,
            .replaceBindings    = replaceBindings,
            .bindings           = bindings,
        };
    }

    [[nodiscard]] constexpr auto ToConfig(const String64& mapName) const noexcept -> ActionConfig {
        return ActionConfig {
            .mapName            = mapName,
            .actionName         = name,
            .kind               = kind,
            .actuationThreshold = actuationThreshold,
            .clampUnitCircle    = clampUnitCircle,
            .replaceBindings    = replaceBindings,
            .bindings           = bindings,
        };
    }
};

struct ActionMapSpec {
    ActionMapConfig            map {};
    COM::Span<const ActionDef> actions {};
};

// Reflection annotations for plain action-input structs (see
// IActionContext::ConfigureMap<T> and IActionReader::Read<T>).
// Bind<...> keeps unit-circle clamping enabled; BindDelta<...> disables
// clamping for raw deltas such as mouse look or scroll wheel.
template <InputBinding... Bindings>
struct Bind {
    static constexpr std::array<InputBinding, sizeof...(Bindings)> kBindings {Bindings...};
    static constexpr bool                                          kClamp = true;
};

template <InputBinding... Bindings>
struct BindDelta {
    static constexpr std::array<InputBinding, sizeof...(Bindings)> kBindings {Bindings...};
    static constexpr bool                                          kClamp = false;
};

namespace TemplatedDetail {

template <typename T>
concept HasStaticActionMapName = requires {
    { T::kActionMap } -> std::convertible_to<std::string_view>;
};

// Converts a reflected field identifier (camelCase or snake_case) into
// "<mapName>.<snake_case>" (e.g. ("sandbox", "resetCamera") -> "sandbox.reset_camera").
[[nodiscard]] constexpr auto ActionNameFromField(std::string_view mapName, std::string_view fieldName) noexcept -> String64 {
    String64 out;
    if (!mapName.empty()) {
        out.append(mapName);
        out.append(".");
    }
    for (size_t i = 0; i < fieldName.size(); ++i) {
        const char c = fieldName[i];
        if (c >= 'A' && c <= 'Z') {
            const char prev     = i > 0 ? fieldName[i - 1] : '\0';
            const char next     = i + 1 < fieldName.size() ? fieldName[i + 1] : '\0';
            const bool boundary = (prev >= 'a' && prev <= 'z') || (prev >= '0' && prev <= '9') ||
                                  (prev >= 'A' && prev <= 'Z' && next >= 'a' && next <= 'z');
            if (boundary && !out.empty() && out[out.size() - 1] != '.' && out[out.size() - 1] != '_') {
                out.append("_");
            }
            const char lower = static_cast<char>(c - 'A' + 'a');
            out.append(std::string_view(&lower, 1));
        } else {
            out.append(std::string_view(&c, 1));
        }
    }
    return out;
}

} // namespace TemplatedDetail

// Where a BeginBindingCapture() request is: still waiting for a device edge, it
// got one, or it was cancelled by its cancel key. Read through
// InputReader::CaptureStatus / InputActions::CaptureStatus.
enum class BindingCaptureStatus : uint8_t {
    Idle = 0,
    Waiting,
    Captured,
    Cancelled,
};

// Why DeserializeBindings() rejected the text it was handed. One enumerator per
// thing a hand-edited or stale bindings file can get wrong.
enum class InputBindingParseError : uint8_t {
    InvalidHeader ZHLN_ANNOTATION(ZHLN::Description<"Input bindings text header is missing or unsupported"> {}) = 1,
    MalformedLine ZHLN_ANNOTATION(ZHLN::Description<"Input bindings line is malformed"> {}),
    UnknownBindingKind ZHLN_ANNOTATION(ZHLN::Description<"Input bindings line names an unknown binding kind"> {}),
    UnknownEnumerator ZHLN_ANNOTATION(ZHLN::Description<"Input bindings line names an unknown key, button, or axis"> {}),
    InvalidNumericValue ZHLN_ANNOTATION(ZHLN::Description<"Input bindings line contains an invalid numeric parameter"> {}),
};

struct InputRoutingConfig {
    SeatRoutingPolicy policy                = SeatRoutingPolicy::SharePrimarySeat;
    SeatMask          keyboardMouseSeatMask = SeatMask::FromSeat(kPrimarySeat);
};

static_assert(std::is_trivially_copyable_v<InputBinding>);
static_assert(std::is_standard_layout_v<ActionID> && std::is_trivially_copyable_v<ActionID>);
static_assert(std::is_standard_layout_v<ActionState> && std::is_trivially_copyable_v<ActionState>);
static_assert(std::is_standard_layout_v<Axis2DValue> && std::is_trivially_copyable_v<Axis2DValue>);
static_assert(std::is_standard_layout_v<InputBinding>);
static_assert(std::is_standard_layout_v<ActionMapConfig> && std::is_trivially_copyable_v<ActionMapConfig>);
static_assert(std::is_standard_layout_v<ActionConfig> && std::is_trivially_copyable_v<ActionConfig>);
static_assert(std::is_standard_layout_v<ActionDef> && std::is_trivially_copyable_v<ActionDef>);
static_assert(std::is_standard_layout_v<ActionMapSpec> && std::is_trivially_copyable_v<ActionMapSpec>);
static_assert(std::is_standard_layout_v<InputRoutingConfig> && std::is_trivially_copyable_v<InputRoutingConfig>);

} // namespace ZHLN

template <>
inline constexpr bool ZHLN::EnableErrorEnum<ZHLN::InputBindingParseError> = true;
