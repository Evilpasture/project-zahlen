// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/Engine/FrameTypes.hpp
//
// Ambient per-frame scalar wrapper types shared between internal engine
// systems (src/engine/Frame.hpp) and COM plugin systems (toolkit/Toolkit/ECS/).
// Unlike raw float/uint64_t they cannot be confused with one another by
// compile-time parameter resolvers.

#include <cstdint>
#include <type_traits>

namespace ZHLN {

struct FrameDt {
    float value = 0.0f;
    constexpr operator float() const noexcept {
        return value;
    }
};

struct FrameAlpha {
    float value = 0.0f;
    constexpr operator float() const noexcept {
        return value;
    }
};

struct FrameIndex {
    uint64_t value = 0;
    constexpr operator uint64_t() const noexcept {
        return value;
    }
};

static_assert(std::is_standard_layout_v<FrameDt> && std::is_trivially_copyable_v<FrameDt>);
static_assert(std::is_standard_layout_v<FrameAlpha> && std::is_trivially_copyable_v<FrameAlpha>);
static_assert(std::is_standard_layout_v<FrameIndex> && std::is_trivially_copyable_v<FrameIndex>);

} // namespace ZHLN
