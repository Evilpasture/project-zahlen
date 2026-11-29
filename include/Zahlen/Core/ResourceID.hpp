// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <type_traits>

namespace ZHLN {

template <typename Tag, uint64_t InvalidValue = 0>
struct ResourceID {
    uint64_t raw = InvalidValue;

    [[nodiscard]] constexpr auto IsValid() const noexcept -> bool {
        return raw != InvalidValue;
    }

    [[nodiscard]] constexpr explicit operator bool() const noexcept {
        return IsValid();
    }

    constexpr auto operator<=>(const ResourceID&) const noexcept = default;
};

template <typename T>
inline constexpr bool IsResourceID = false;

template <typename Tag, uint64_t InvalidValue>
inline constexpr bool IsResourceID<ResourceID<Tag, InvalidValue>> = true;

} // namespace ZHLN

template <typename Tag, uint64_t InvalidValue>
struct std::hash<ZHLN::ResourceID<Tag, InvalidValue>> {
    [[nodiscard]] constexpr auto operator()(ZHLN::ResourceID<Tag, InvalidValue> id) const noexcept -> std::size_t {
        return std::hash<uint64_t> {}(id.raw);
    }
};
