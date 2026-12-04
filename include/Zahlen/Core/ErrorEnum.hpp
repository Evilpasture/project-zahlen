// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <type_traits>

namespace ZHLN {

// Opt-in marker for an enum that *is* an error vocabulary: its enumerators carry
// ZHLN::Description annotations, its ordinals are the protocol's (uint8_t, from
// 1, no gaps), and it may be rendered as text without any registry.
//
// Modelled on EnableEnumFlags in Core/EnumFlags.hpp, for the same reason: an
// enum is formattable because its owner said so, not because it happens to be
// an enum. `std::formatter` is specialised for ErrorEnum only, so a KeyCode, a
// VkResult or a third-party enum stays inert unless its owner asks for text.
//
// This header deliberately includes nothing but <type_traits>: every vocabulary
// header (Core/SharedLibrary.hpp, Threading/TaskSystem.hpp, an extension's
// types) has to be able to opt in without pulling reflection, <format> or the
// compiler's <meta> support into its own include graph.
template <typename E>
inline constexpr bool EnableErrorEnum = false;

// A second, narrower opt-in: the enumerator's Description is a std::format
// template ('{}' inside) rather than a finished sentence -- CDN::Error and
// Wire::Error write their wording that way and fill it at the failure site with
// Reflect::FormatEnumMessage(e, args...).
//
// Such an enumerator renders as its *label* ("ZHLN::CDN::Error::NotFound"),
// never as a sentence with holes in it: printing the raw template produced lines
// like "the CDN has no asset at '{}' (HTTP 404)." that a reader takes for a real
// quote. Core/ErrorEnum keeps the two opt-ins separate so a checker can require
// the allowlist entry (§5.2 of the descriptive-enum plan) only where it is due.
template <typename E>
inline constexpr bool EnableTemplateEnum = false;

template <typename E>
concept ErrorEnum = std::is_enum_v<E> && EnableErrorEnum<E>;

template <typename E>
concept TemplateEnum = ErrorEnum<E> && EnableTemplateEnum<E>;

} // namespace ZHLN
