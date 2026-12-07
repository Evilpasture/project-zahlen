// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// INTERNAL (src/): not part of the public API. Public code uses
// COM::Result<T, E> (Zahlen/Core/COM/Types.hpp) with per-subsystem E enums
// and StringID for interned messages. ErrorCode never crosses a plugin
// dlopen/dlclose boundary; src/core/ErrorBridge.hpp translates internal codes
// to public COM errors at the engine COM seam.

#include <Zahlen/Core/Hash.hpp>
#include <Zahlen/Core/Platform.hpp>
#include <Zahlen/Core/Reflection/Core.hpp>
#include <Zahlen/Core/Reflection/Enums.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>

namespace ZHLN {

extern void ERROR_CODE_CANNOT_BE_ZERO();

// One enumerator of an enum's compile-time error category descriptor in
// .rodata. Every string_view points at static reflection storage owned by
// libzahlen_engine -- no heap copy, no runtime registration, no mutex.
struct ErrorCategoryEntry {
    uint32_t         value = 0;
    std::string_view name {};
    std::string_view message {};
};

struct ErrorCategoryDesc {
    uint32_t                  hash       = 0;
    std::string_view          name {};
    const ErrorCategoryEntry* entries    = nullptr;
    std::size_t               entryCount = 0;

    [[nodiscard]] constexpr auto Entries() const noexcept -> std::span<const ErrorCategoryEntry> {
        return {entries, entryCount};
    }

    [[nodiscard]] constexpr auto Find(const uint32_t target) const noexcept -> const ErrorCategoryEntry* {
        for (std::size_t i = 0; i < entryCount; ++i) {
            if (entries[i].value == target) {
                return &entries[i];
            }
        }
        return nullptr;
    }
};

namespace TemplatedDetail {

template <typename E>
    requires std::is_enum_v<E>
inline constexpr auto kErrorCategoryEntries = []() consteval {
    constexpr auto&                            src = Reflect::kEnumEntries<E>;
    std::array<ErrorCategoryEntry, src.size()> out {};
    for (std::size_t i = 0; i < src.size(); ++i) {
        out[i] = ErrorCategoryEntry {
            .value   = static_cast<uint32_t>(src[i].value),
            .name    = src[i].name,
            .message = !src[i].message.empty() ? src[i].message : src[i].name,
        };
    }
    return out;
}();

template <typename E>
    requires std::is_enum_v<E>
inline constexpr ErrorCategoryDesc kErrorCategoryDesc {
    .hash       = Hash32(Reflect::ScopedTypeName<E>()),
    .name       = Reflect::ScopedTypeName<E>(),
    .entries    = kErrorCategoryEntries<E>.empty() ? nullptr : kErrorCategoryEntries<E>.data(),
    .entryCount = kErrorCategoryEntries<E>.size(),
};

} // namespace TemplatedDetail

// Engine-internal self-describing error carrier (16 bytes, two registers in
// SysV ABI). Constructing from an enum stores a pointer straight to its
// .rodata ErrorCategoryDesc alongside the enumerator's value -- pure
// constexpr, zero constructor side effects, zero runtime registry, and zero
// exported DSO symbols.
//
// The category hash is Hash32(Reflect::ScopedTypeName<E>()), not
// CanonicalTypeName: canonical names reject anonymous-namespace enums, which
// are legitimate .cpp-local error enums. Equality and get<E>() compare the
// hash when descriptor addresses differ, so distinct instantiations still
// agree.
struct ErrorCode {
    constexpr ErrorCode() noexcept = default;

    template <typename E>
        requires std::is_enum_v<E>
    constexpr ErrorCode(E val) noexcept
        : desc(&TemplatedDetail::kErrorCategoryDesc<E>)
        , value(static_cast<uint32_t>(val)) {
        static_assert(
            !Reflect::EnumHasValue<E>(0),
            "Error enums must not contain a 0 enumerator: ErrorCode's value word uses 0 for 'no "
            "error'. Start error enumerators at 1; translate foreign codes at the "
            "boundary into the domain enum that owns them instead."
        );
        if (static_cast<uint32_t>(val) == 0) {
            if consteval {
                ERROR_CODE_CANNOT_BE_ZERO();
            } else {
                DebugBreak();
            }
        }
    }

    [[nodiscard]] constexpr explicit operator bool() const noexcept {
        return value != 0;
    }

    // Monadic extraction (mirrors std::get_if / any_cast): engaged iff this
    // code's category is E. Value matching is plain equality
    // (`code == E::Member` or `code.get<E>() == E::Member`).
    template <typename E>
        requires std::is_enum_v<E>
    [[nodiscard]] constexpr auto get() const noexcept -> std::optional<E> {
        if (desc != nullptr && desc->hash == Hash32(Reflect::ScopedTypeName<E>())) {
            return static_cast<E>(value);
        }
        return std::nullopt;
    }

    [[nodiscard]] constexpr auto Category() const noexcept -> const ErrorCategoryDesc* {
        return desc;
    }
    [[nodiscard]] constexpr auto CategoryHash() const noexcept -> uint32_t {
        return desc != nullptr ? desc->hash : 0u;
    }
    [[nodiscard]] constexpr auto Value() const noexcept -> uint32_t {
        return value;
    }

    [[nodiscard]] constexpr auto operator==(const ErrorCode& other) const noexcept -> bool {
        return value == other.value && (desc == other.desc || CategoryHash() == other.CategoryHash());
    }

    template <typename E>
        requires std::is_enum_v<E>
    [[nodiscard]] constexpr auto operator==(E other) const noexcept -> bool {
        return desc != nullptr
            && value == static_cast<uint32_t>(other)
            && desc->hash == Hash32(Reflect::ScopedTypeName<E>());
    }

  private:
    const ErrorCategoryDesc* desc  = nullptr;
    uint32_t                 value = 0;
};

static_assert(sizeof(ErrorCode) == 2 * sizeof(void*));
static_assert(std::is_standard_layout_v<ErrorCode> && std::is_trivially_copyable_v<ErrorCode>);

} // namespace ZHLN
