// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/Core/StringID.hpp
//
// Interned message handle. A StringID is 4 bytes, standard-layout and
// trivially copyable, so it crosses the COM boundary like any other wire
// word. The bytes it names live in libzahlen_engine-owned storage (copied
// at InternString time, never freed, safe across dlclose); ResolveString
// returns a view into that storage with no allocation. Formatting a
// StringID writes the resolved view directly to the format context --
// no std::string is ever built on the error path.
//
// Use StringID for repeated, bounded strings: log channels, error
// categories, static messages. Use FixedString (Zahlen/Core/String.hpp)
// for unique runtime payloads (RecordDetail detail): interning those
// would grow the table without bound.

#include <Zahlen/Common.h>
#include <cstdint>
#include <format>
#include <string_view>

namespace ZHLN {

struct StringID {
    uint32_t id = 0; // 0 = empty / invalid

    constexpr StringID() noexcept = default;
    constexpr explicit StringID(uint32_t value) noexcept: id(value) {
    }

    [[nodiscard]] constexpr explicit operator bool() const noexcept {
        return id != 0;
    }
    constexpr auto operator<=>(const StringID&) const noexcept = default;
};

static_assert(sizeof(StringID) == 4);
static_assert(std::is_standard_layout_v<StringID> && std::is_trivially_copyable_v<StringID>);

// Copies `text` into engine-owned storage (deduped) and returns its handle.
// Thread-safe. The returned view from ResolveString stays valid for the
// lifetime of the process.
ZHLN_API auto InternString(std::string_view text) noexcept -> StringID;
ZHLN_API auto ResolveString(StringID id) noexcept -> std::string_view;

} // namespace ZHLN

namespace std {
template <>
struct formatter<ZHLN::StringID, char> {
    constexpr auto parse(format_parse_context& ctx) -> format_parse_context::iterator {
        return ctx.begin();
    }
    auto format(ZHLN::StringID id, format_context& ctx) const -> format_context::iterator {
        return std::format_to(ctx.out(), "{}", ZHLN::ResolveString(id));
    }
};
} // namespace std
