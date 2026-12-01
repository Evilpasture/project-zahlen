// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Threading/Mutex.hpp>
#include <atomic>
#include <type_traits>

namespace ZHLN {

// Per-buffer cross-thread state: how many external views (e.g. a PEP 3118
// export handed to Python) currently point at the storage, and the lock that
// serialises shadow copies of it. This belongs next to BufferView because it is
// buffer lifecycle, not a concurrency primitive -- Threading/ ships primitives
// that know nothing about what they protect.
struct alignas(64) BufferSync {
    std::atomic<int> viewExportCount {0};
    ZHLN::Mutex      shadowLock;
};

static_assert(std::is_nothrow_default_constructible_v<BufferSync>);
static_assert(std::is_trivially_destructible_v<BufferSync>);
static_assert(std::is_standard_layout_v<BufferSync>);

} // namespace ZHLN
