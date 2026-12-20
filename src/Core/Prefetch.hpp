// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <concepts>

#if defined(_MSC_VER)
#include <intrin.h>
#endif

// The two parameters of a prefetch are compile-time hints, not values: the
// builtin takes them as immediates and rejects anything else. They are types for
// the same reason the queue roles are: nothing ever stores one, passes one at
// runtime, or switches on it -- the tags simply state the integer each hint
// stands for, which is what Format::* tags do for VkFormat.
namespace ZHLN {

namespace PrefetchAccess {

// __builtin_prefetch's second argument: 0 reads, 1 writes. That integer is the
// whole of what a tag states -- which access it is, is the type.
struct Read {
    static constexpr int builtin = 0;
};

struct Write {
    static constexpr int builtin = 1;
};

} // namespace PrefetchAccess

namespace PrefetchLevel {

// __builtin_prefetch's third argument: locality 3 to 0, meaning "keep it close"
// down to "streaming, do not keep it". The names are the cache each one targets
// on a machine that has them; the numbers are what the builtin is told. The MSVC
// branch below asks which tag it was given rather than re-deriving that from the
// numbers, so the mapping lives in one place per level.
struct L1 {
    static constexpr int locality = 3;
};

struct L2 {
    static constexpr int locality = 2;
};

struct L3 {
    static constexpr int locality = 1;
};

struct Stream {
    static constexpr int locality = 0;
};

} // namespace PrefetchLevel

template <typename T>
concept PrefetchAccessTag = std::same_as<T, PrefetchAccess::Read> || std::same_as<T, PrefetchAccess::Write>;

template <typename T>
concept PrefetchLevelTag =
    std::same_as<T, PrefetchLevel::L1> || std::same_as<T, PrefetchLevel::L2> || std::same_as<T, PrefetchLevel::L3> ||
    std::same_as<T, PrefetchLevel::Stream>;

template <PrefetchAccessTag Access = PrefetchAccess::Read, PrefetchLevelTag Level = PrefetchLevel::L1>
[[gnu::always_inline]] inline void Prefetch(const void* addr) noexcept {
#if defined(__clang__) || defined(__GNUC__)
    __builtin_prefetch(addr, Access::builtin, Level::locality);
#elif defined(_MSC_VER)
    if constexpr (std::same_as<Access, PrefetchAccess::Write>) {
#if defined(_M_X64) || defined(_M_IX86)
        _m_prefetchw(const_cast<void*>(addr));
#else
        _mm_prefetch(static_cast<const char*>(addr), _MM_HINT_T0);
#endif
    } else if constexpr (std::same_as<Level, PrefetchLevel::L1>) {
        _mm_prefetch(static_cast<const char*>(addr), _MM_HINT_T0);
    } else if constexpr (std::same_as<Level, PrefetchLevel::L2>) {
        _mm_prefetch(static_cast<const char*>(addr), _MM_HINT_T1);
    } else {
        // L3 and Stream: both are "do not expect to reuse this soon enough to
        // keep it", which is what non-temporal says.
        _mm_prefetch(static_cast<const char*>(addr), _MM_HINT_NTA);
    }
#endif
}

} // namespace ZHLN
