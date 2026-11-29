// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <type_traits>
namespace ZHLN {
struct AnimationID {
    uint32_t id = UINT32_MAX;

    [[nodiscard]] constexpr auto IsValid() const noexcept -> bool {
        return id != UINT32_MAX;
    }

    [[nodiscard]] constexpr explicit operator bool() const noexcept {
        return IsValid();
    }

    constexpr auto operator<=>(const AnimationID&) const noexcept = default;
};

static_assert(std::is_standard_layout_v<AnimationID> && std::is_trivially_copyable_v<AnimationID>);
} // namespace ZHLN

template <>
struct std::hash<ZHLN::AnimationID> {
    [[nodiscard]] constexpr auto operator()(ZHLN::AnimationID handle) const noexcept -> std::size_t {
        return std::hash<uint32_t> {}(handle.id);
    }
};
