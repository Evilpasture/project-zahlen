// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Process-wide string interning for ZHLN::StringID (Zahlen/Core/StringID.hpp).
//
// The table lives in libzahlen_engine so every DSO in the process shares one
// copy: a plugin can intern a channel name and the host can resolve it without
// agreeing on a container layout or a CRT. Strings are copied on intern and
// never released, so a resolved view stays valid for the lifetime of the
// process even after the DSO that interned it is unloaded -- the same rule the
// error-category table follows.
//
// Interning is for bounded, repeated text (channels, categories, static
// messages). Unique per-occurrence payloads belong in a FixedString: interning
// them would grow the table without bound.

#include <Zahlen/Core/StringID.hpp>

#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ZHLN {
namespace {

// deque, not vector: nodes are stable, so a std::string_view taken from an
// entry never dangles when the table grows.
using Arena = std::deque<std::string>;

auto Mutex() noexcept -> std::mutex& {
    static std::mutex mutex;
    return mutex;
}

// Index 0 is reserved for the empty/invalid id, so `StringID {}` resolves to
// "" instead of being an out-of-range read.
auto Table() noexcept -> Arena& {
    static Arena arena = [] {
        Arena seeded;
        seeded.emplace_back();
        return seeded;
    }();
    return arena;
}

// Keyed by a string_view into the arena above; every key outlives the map.
auto Index() noexcept -> std::unordered_map<std::string_view, uint32_t>& {
    static std::unordered_map<std::string_view, uint32_t> index;
    return index;
}

} // namespace

auto InternString(const std::string_view text) noexcept -> StringID {
    if (text.empty()) {
        return StringID {};
    }
    const std::scoped_lock lock(Mutex());
    auto&                  index = Index();
    if (const auto it = index.find(text); it != index.end()) {
        return StringID {it->second};
    }
    if (Table().size() >= UINT32_MAX) {
        // Exhaustion is a programming error, not a runtime condition: report
        // it as "no string" rather than handing back a wrapped id.
        return StringID {};
    }
    auto& stored = Table().emplace_back(text);
    const auto id = static_cast<uint32_t>(Table().size() - 1);
    index.emplace(std::string_view(stored), id);
    return StringID {id};
}

auto ResolveString(const StringID id) noexcept -> std::string_view {
    const std::scoped_lock lock(Mutex());
    const auto&            table = Table();
    if (id.id >= table.size()) {
        return {};
    }
    return std::string_view(table[id.id]);
}

} // namespace ZHLN
