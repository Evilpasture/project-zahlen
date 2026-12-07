// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// INTERNAL (src/): not part of the public API. Public code uses
// COM::Result<T, E> (Zahlen/Core/COM/Types.hpp) with per-subsystem E enums and
// StringID for interned messages. src/core/ErrorBridge.hpp is the one place
// that translates this model to a public E; everywhere else includes this
// header, or core/ErrorCode.hpp, because it names the type itself.

// core/Error.hpp
//
// Formats ZHLN::ErrorCode directly from its .rodata ErrorCategoryDesc pointer
// as "Category::Name: message" (falling back to "error 0x...:N" for an empty
// code or an unlisted enumerator value). No registry, no mutex, no heap
// allocation beyond the caller's format target.

#include <core/ErrorCode.hpp>
#include <format>

namespace std {
template <>
struct formatter<ZHLN::ErrorCode, char> {
    constexpr auto parse(format_parse_context& ctx) -> format_parse_context::iterator {
        return ctx.begin();
    }

    auto format(const ZHLN::ErrorCode& code, format_context& ctx) const -> format_context::iterator {
        if (const auto* desc = code.Category()) {
            if (const auto* entry = desc->Find(code.Value())) {
                return std::format_to(ctx.out(), "{}::{}: {}", desc->name, entry->name, entry->message);
            }
        }
        return std::format_to(ctx.out(), "error {:#010x}:{}", code.CategoryHash(), code.Value());
    }
};
} // namespace std
