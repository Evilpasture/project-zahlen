// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Core/Reflection/Enums.hpp>
#include <format>
#include <string>
#include <string_view>
#include <type_traits>

namespace ZHLN::Reflect {

#if ZHLN_REFLECTION_AVAILABLE

template <typename E>
    requires std::is_enum_v<E>
constexpr auto EnumToFlagsString(E value, std::string& out_buffer) -> std::string_view {
    out_buffer.clear();
    using Under          = std::underlying_type_t<E>;
    const auto val_under = static_cast<Under>(value);

    for (const auto& entry : kEnumEntries<E>) {
        const auto enum_under = static_cast<Under>(entry.value);
        if (enum_under != 0 && (val_under & enum_under) == enum_under) {
            if (!out_buffer.empty()) {
                out_buffer += " | ";
            }
            out_buffer += entry.name;
        }
    }

    if (out_buffer.empty() && val_under == 0) {
        return EnumToString(value);
    }
    return out_buffer;
}

#endif

template <typename E, typename... Args>
    requires std::is_enum_v<E>
inline auto FormatEnumMessage(E value, Args&&... args) -> std::string {
    std::string_view fmt = EnumToMessage(value);
    if constexpr (sizeof...(Args) == 0) {
        return std::string(fmt);
    } else {
        return std::vformat(fmt, std::make_format_args(args...));
    }
}

// An annotated message is either a finished sentence or a std::format template
// (CDN::Error and Wire::Error word theirs as templates and fill them where the
// failure was detected). The two rendering paths below have to know which, or
// they print a sentence with '{}' standing in for the URL.
template <typename E>
    requires std::is_enum_v<E>
constexpr auto EnumMessageIsTemplate(E value) noexcept -> bool {
    return EnumToMessage(value).find('{') != std::string_view::npos;
}


// "Scope::Name: message", or "Scope::Name" when the annotation is a std::format
// template -- the one place an error becomes text, and the text never carries a
// placeholder a reader would mistake for a quote. Lives here rather than in
// ZHLN::COM because a log line written inside Core must not include the COM
// header to render its own vocabulary.
template <typename E>
    requires std::is_enum_v<E>
inline auto FormatErrorText(E value) -> std::string {
    constexpr auto& entries = kEnumEntries<E>;
    for (const auto& entry : entries) {
        if (entry.value == value) {
            if (entry.message.find('{') != std::string_view::npos) {
                return std::format("{}::{}", ScopedTypeName<E>(), entry.name);
            }
            const std::string_view message =
                !entry.message.empty() ? std::string_view(entry.message) : std::string_view(entry.name);
            return std::format("{}::{}: {}", ScopedTypeName<E>(), entry.name, message);
        }
    }
    return std::format("{}::<unlisted>", ScopedTypeName<E>());
}

} // namespace ZHLN::Reflect

namespace std {

// The formatter renders the message, and only the message: an enum that is
// templated renders as its label instead, because a half-filled template is a
// lie a reader cannot detect. The failure site that *has* the arguments calls
// FormatEnumMessage(e, args...) and gets the filled sentence.
template <typename E>
    requires std::is_enum_v<E>
struct formatter<E, char> : formatter<string_view, char> {
    template <typename FormatContext>
    auto format(E val, FormatContext& ctx) const {
        if (ZHLN::Reflect::EnumMessageIsTemplate(val)) {
            return std::format_to(
                ctx.out(), "{}::{}", ZHLN::Reflect::ScopedTypeName<E>(), ZHLN::Reflect::EnumToString(val)
            );
        }
        return formatter<string_view, char>::format(ZHLN::Reflect::EnumToMessage(val), ctx);
    }
};

} // namespace std
