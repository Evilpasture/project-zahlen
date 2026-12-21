// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "BindingCodec.hpp"
#include <Zahlen/Core/Hash.hpp>
#include <Zahlen/Core/Optional.hpp>
#include <Zahlen/Core/Reflection/Enums.hpp>
#include <Zahlen/Input/Input.hpp>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <span>
#include <vector>

namespace ZHLN {

static_assert(Reflect::EnumCount<KeyCode>() == kKeyCodeCount, "KeyCode enumerators must stay contiguous with kKeyCodeCount");
static_assert(Reflect::EnumCount<GamepadButton>() == kGamepadButtonCount, "GamepadButton enumerators must stay contiguous");
static_assert(Reflect::EnumCount<GamepadAxis>() == kGamepadAxisCount, "GamepadAxis enumerators must stay contiguous");

namespace {

[[nodiscard]] constexpr auto TrimWhitespace(std::string_view sv) noexcept -> std::string_view {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r')) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r')) {
        sv.remove_suffix(1);
    }
    return sv;
}

[[nodiscard]] auto FormatModifiers(KeyModifiers mods) -> std::string {
    if (mods == KeyModifiers::None) {
        return "None";
    }
    std::string out;
    const auto  appendFlag = [&](KeyModifiers bit, std::string_view label) {
        if ((mods & bit) != KeyModifiers::None) {
            if (!out.empty()) {
                out.push_back('+');
            }
            out.append(label);
        }
    };
    appendFlag(KeyModifiers::Shift, "Shift");
    appendFlag(KeyModifiers::Ctrl, "Ctrl");
    appendFlag(KeyModifiers::Alt, "Alt");
    appendFlag(KeyModifiers::Super, "Super");
    return out;
}

[[nodiscard]] auto ParseModifiers(std::string_view token) noexcept -> Optional<KeyModifiers> {
    if (token.empty() || token == "None") {
        return KeyModifiers::None;
    }
    KeyModifiers mods = KeyModifiers::None;
    size_t       pos  = 0;
    while (pos < token.size()) {
        const size_t           plus = token.find('+', pos);
        const std::string_view part = (plus == std::string_view::npos) ? token.substr(pos) : token.substr(pos, plus - pos);
        if (part == "Shift") {
            mods |= KeyModifiers::Shift;
        } else if (part == "Ctrl") {
            mods |= KeyModifiers::Ctrl;
        } else if (part == "Alt") {
            mods |= KeyModifiers::Alt;
        } else if (part == "Super") {
            mods |= KeyModifiers::Super;
        } else {
            return Optional<KeyModifiers> {};
        }
        if (plus == std::string_view::npos) {
            break;
        }
        pos = plus + 1;
    }
    return mods;
}

[[nodiscard]] auto ParseFloatToken(std::string_view token) noexcept -> Optional<float> {
    token = TrimWhitespace(token);
    if (token.empty()) {
        return Optional<float> {};
    }
    float      value     = 0.0f;
    const auto [ptr, ec] = std::from_chars(token.data(), token.data() + token.size(), value);
    if (ec != std::errc {} || ptr != token.data() + token.size()) {
        return Optional<float> {};
    }
    return value;
}

[[nodiscard]] auto FormatBindingSlotToken(const InputBinding& binding, size_t index) -> std::string_view {
    switch (binding.kind) {
        case InputBindingKind::Key:
            return (index == 0) ? Reflect::EnumToString(binding.keys[0]) : "-";
        case InputBindingKind::KeyChord:
        case InputBindingKind::Composite1DKeys:
            return (index < 2) ? Reflect::EnumToString(binding.keys[index]) : "-";
        case InputBindingKind::Composite2DKeys:
            return (index < 4) ? Reflect::EnumToString(binding.keys[index]) : "-";
        case InputBindingKind::MouseButton:
            return (index == 0) ? Reflect::EnumToString(binding.mouseButton) : "-";
        case InputBindingKind::GamepadButton:
            return (index == 0) ? Reflect::EnumToString(binding.gamepadButtons[0]) : "-";
        case InputBindingKind::GamepadChord:
        case InputBindingKind::Composite1DGamepad:
            return (index < 2) ? Reflect::EnumToString(binding.gamepadButtons[index]) : "-";
        case InputBindingKind::Composite2DGamepad:
            return (index < 4) ? Reflect::EnumToString(binding.gamepadButtons[index]) : "-";
        case InputBindingKind::GamepadAxis1D:
            return (index == 0) ? Reflect::EnumToString(binding.gamepadAxes[0]) : "-";
        case InputBindingKind::GamepadStick2D:
            return (index < 2) ? Reflect::EnumToString(binding.gamepadAxes[index]) : "-";
        default:
            return "-";
    }
}

template <typename EnumT>
[[nodiscard]] auto ParseEnumSlotToken(std::string_view token, EnumT emptyValue = EnumT {}) noexcept -> Optional<EnumT> {
    if (token == "-") {
        return emptyValue;
    }
    return Reflect::StringToEnum<EnumT>(token);
}

[[nodiscard]] auto ParseBindingCodeTokens(InputBinding& binding, std::span<const std::string_view, 4> tokens) noexcept -> bool {
    switch (binding.kind) {
        case InputBindingKind::Key:
        case InputBindingKind::KeyChord:
        case InputBindingKind::Composite1DKeys:
        case InputBindingKind::Composite2DKeys:
            for (size_t i = 0; i < 4; ++i) {
                const auto parsed = ParseEnumSlotToken<KeyCode>(tokens[i], KeyCode::Unknown);
                if (!parsed) {
                    return false;
                }
                binding.keys[i] = *parsed;
            }
            return true;

        case InputBindingKind::MouseButton: {
            const auto mb = ParseEnumSlotToken<MouseButton>(tokens[0], MouseButton::Left);
            if (!mb) {
                return false;
            }
            binding.mouseButton = *mb;
            for (size_t i = 1; i < 4; ++i) {
                if (!ParseEnumSlotToken<MouseButton>(tokens[i], MouseButton::Left)) {
                    return false;
                }
            }
            return true;
        }

        case InputBindingKind::GamepadButton:
        case InputBindingKind::GamepadChord:
        case InputBindingKind::Composite1DGamepad:
        case InputBindingKind::Composite2DGamepad:
            for (size_t i = 0; i < 4; ++i) {
                const auto parsed = ParseEnumSlotToken<GamepadButton>(tokens[i], GamepadButton::South);
                if (!parsed) {
                    return false;
                }
                binding.gamepadButtons[i] = *parsed;
            }
            return true;

        case InputBindingKind::GamepadAxis1D:
        case InputBindingKind::GamepadStick2D:
            for (size_t i = 0; i < 2; ++i) {
                const auto parsed = ParseEnumSlotToken<GamepadAxis>(tokens[i], GamepadAxis::LeftX);
                if (!parsed) {
                    return false;
                }
                binding.gamepadAxes[i] = *parsed;
            }
            return tokens[2] == "-" && tokens[3] == "-";

        default:
            return true;
    }
}

} // namespace

auto SerializeBindings(const ActionMapStore& store) -> std::string {
    std::string out = "ZHLN_INPUT_BINDINGS_V1\n";
    for (const InputActionMap& map : store.ActionMaps()) {
        std::format_to(
            std::back_inserter(out),
            "map\t{}\t{}\t{}\t{}\t{}\n",
            map.Name(),
            map.Priority(),
            map.Enabled() ? 1 : 0,
            map.BlocksLowerPriority() ? 1 : 0,
            map.ConsumePhysicalInputs() ? 1 : 0
        );
        for (const InputAction& action : map.Actions()) {
            std::format_to(
                std::back_inserter(out),
                "action\t{}\t{}\t{}\t{}\t{:.6g}\n",
                map.Name(),
                action.Name(),
                Reflect::EnumToString(action.Kind()),
                action.ClampUnitCircle() ? 1 : 0,
                action.ActuationThreshold()
            );
            for (const InputBinding& b : action.Bindings()) {
                std::format_to(
                    std::back_inserter(out),
                    "bind\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{:.6g}\t{:.6g}\t{:.6g}\n",
                    map.Name(),
                    action.Name(),
                    Reflect::EnumToString(b.kind),
                    FormatBindingSlotToken(b, 0),
                    FormatBindingSlotToken(b, 1),
                    FormatBindingSlotToken(b, 2),
                    FormatBindingSlotToken(b, 3),
                    FormatModifiers(b.modifiers),
                    b.strictModifiers ? 1 : 0,
                    b.bypassUiCapture ? 1 : 0,
                    b.scaleX,
                    b.scaleY,
                    b.threshold
                );
            }
        }
    }
    return out;
}

auto DeserializeBindings(std::string_view text, ActionMapStore& store) -> std::expected<void, InputBindingParseError> {
    size_t pos = 0;

    const auto nextLine = [&]() noexcept -> Optional<std::string_view> {
        while (pos < text.size()) {
            const size_t           nl   = text.find('\n', pos);
            const std::string_view raw  = (nl == std::string_view::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
            pos                         = (nl == std::string_view::npos) ? text.size() : (nl + 1);
            const std::string_view line = TrimWhitespace(raw);
            if (line.empty() || line.starts_with('#')) {
                continue;
            }
            return line;
        }
        return Optional<std::string_view> {};
    };

    const auto splitTabs = [](std::string_view line, std::vector<std::string_view>& fields) {
        fields.clear();
        size_t start = 0;
        while (true) {
            const size_t tab = line.find('\t', start);
            if (tab == std::string_view::npos) {
                fields.push_back(TrimWhitespace(line.substr(start)));
                break;
            }
            fields.push_back(TrimWhitespace(line.substr(start, tab - start)));
            start = tab + 1;
        }
    };

    const auto header = nextLine();
    if (!header || *header != "ZHLN_INPUT_BINDINGS_V1") {
        return std::unexpected(InputBindingParseError::InvalidHeader);
    }

    std::vector<InputActionMap> parsedMaps;
    const auto                  findOrMakeMap = [&](std::string_view mapName) -> InputActionMap& {
        const uint64_t id = Hash64(mapName);
        for (InputActionMap& m : parsedMaps) {
            if (m.Id() == id) {
                return m;
            }
        }
        parsedMaps.emplace_back(mapName, 0);
        return parsedMaps.back();
    };

    std::vector<std::string_view> cols;
    while (auto line = nextLine()) {
        splitTabs(*line, cols);
        if (cols.empty()) {
            continue;
        }

        if (cols[0] == "map") {
            if (cols.size() != 6 || cols[1].empty()) {
                return std::unexpected(InputBindingParseError::MalformedLine);
            }
            int32_t    prio        = 0;
            const auto [pPtr, pEc] = std::from_chars(cols[2].data(), cols[2].data() + cols[2].size(), prio);
            if (pEc != std::errc {} || pPtr != cols[2].data() + cols[2].size()) {
                return std::unexpected(InputBindingParseError::InvalidNumericValue);
            }
            InputActionMap& m = findOrMakeMap(cols[1]);
            m.SetPriority(prio);
            m.SetEnabled(cols[3] != "0");
            m.SetBlocksLowerPriority(cols[4] != "0");
            m.SetConsumePhysicalInputs(cols[5] != "0");
        } else if (cols[0] == "action") {
            if (cols.size() != 6 || cols[1].empty() || cols[2].empty()) {
                return std::unexpected(InputBindingParseError::MalformedLine);
            }
            const auto kind = Reflect::StringToEnum<ActionKind>(cols[3]);
            if (!kind) {
                return std::unexpected(InputBindingParseError::UnknownEnumerator);
            }
            const auto thresh = ParseFloatToken(cols[5]);
            if (!thresh) {
                return std::unexpected(InputBindingParseError::InvalidNumericValue);
            }
            InputActionMap& m   = findOrMakeMap(cols[1]);
            InputAction&    act = m.AddAction(cols[2], *kind);
            act.ClearBindings();
            act.SetClampUnitCircle(cols[4] != "0");
            act.SetActuationThreshold(*thresh);
        } else if (cols[0] == "bind") {
            if (cols.size() != 14 || cols[1].empty() || cols[2].empty()) {
                return std::unexpected(InputBindingParseError::MalformedLine);
            }
            const auto bKind = Reflect::StringToEnum<InputBindingKind>(cols[3]);
            if (!bKind) {
                return std::unexpected(InputBindingParseError::UnknownBindingKind);
            }
            const auto mods = ParseModifiers(cols[8]);
            const auto sx   = ParseFloatToken(cols[11]);
            const auto sy   = ParseFloatToken(cols[12]);
            const auto th   = ParseFloatToken(cols[13]);

            InputBinding binding {
                .kind            = *bKind,
                .modifiers       = mods.value_or(KeyModifiers::None),
                .strictModifiers = (cols[9] != "0"),
                .bypassUiCapture = (cols[10] != "0"),
            };
            const std::array<std::string_view, 4> slotTokens {cols[4], cols[5], cols[6], cols[7]};
            if (!mods || !ParseBindingCodeTokens(binding, slotTokens)) {
                return std::unexpected(InputBindingParseError::UnknownEnumerator);
            }
            if (!sx || !sy || !th) {
                return std::unexpected(InputBindingParseError::InvalidNumericValue);
            }
            binding.scaleX    = *sx;
            binding.scaleY    = *sy;
            binding.threshold = *th;

            InputActionMap& m   = findOrMakeMap(cols[1]);
            auto            act = m.FindAction(cols[2]);
            if (!act) {
                act = m.AddAction(cols[2], ActionKind::Digital);
            }
            act->AppendBinding(binding);
        } else {
            return std::unexpected(InputBindingParseError::MalformedLine);
        }
    }

    store.ApplyParsedMaps(parsedMaps);
    return {};
}

} // namespace ZHLN
