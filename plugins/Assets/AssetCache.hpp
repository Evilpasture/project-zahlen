// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Core/HashMap.hpp>
#include <Zahlen/Threading/Mutex.hpp>
#include <concepts>
#include <cstdint>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

namespace ZHLN::Assets {

// Thread-safe keyed cache of heap-allocated assets. When `RetainReplaced` is
// true, overwritten entries remain alive until Clear() so borrowed spans handed
// out earlier (e.g. EnvironmentPixels) stay valid per the IAssetLibrary contract.
// When false, replaced entries are destroyed outside the mutex immediately.
template <typename T, bool RetainReplaced = false>
class AssetCache {
  public:
    AssetCache() = default;
    ~AssetCache() { Clear(); }

    AssetCache(const AssetCache&)            = delete;
    AssetCache& operator=(const AssetCache&) = delete;

    AssetCache(AssetCache&& other) noexcept {
        Lock(_mutex, [&] {
            Lock(other._mutex, [&] {
                _entries    = std::move(other._entries);
                _keyToIndex = std::move(other._keyToIndex);
                _retired    = std::move(other._retired);
            });
        });
    }

    auto operator=(AssetCache&& other) noexcept -> AssetCache& {
        if (this != &other) {
            std::vector<Entry>              oldEntries;
            std::vector<std::unique_ptr<T>> oldRetired;
            Lock(_mutex, [&] {
                Lock(other._mutex, [&] {
                    oldEntries  = std::exchange(_entries, std::move(other._entries));
                    _keyToIndex = std::move(other._keyToIndex);
                    oldRetired  = std::exchange(_retired, std::move(other._retired));
                });
            });
        }
        return *this;
    }

    template <typename Fn>
        requires std::invocable<Fn, T&> && std::is_void_v<std::invoke_result_t<Fn, T&>>
    auto With(uint64_t hash, Fn&& fn) const -> bool {
        return Lock(_mutex, [&]() -> bool {
            const auto index = _keyToIndex.Find(hash);
            if (!index) return false;
            T* ptr = _entries[*index].value.get();
            if (ptr == nullptr) return false;
            std::forward<Fn>(fn)(*ptr);
            return true;
        });
    }

    template <typename Fn>
        requires std::invocable<Fn, T&> && (!std::is_void_v<std::invoke_result_t<Fn, T&>>)
    [[nodiscard]] auto With(uint64_t hash, Fn&& fn) const
        -> std::optional<std::remove_cvref_t<std::invoke_result_t<Fn, T&>>> {
        using Ret = std::remove_cvref_t<std::invoke_result_t<Fn, T&>>;
        return Lock(_mutex, [&]() -> std::optional<Ret> {
            const auto index = _keyToIndex.Find(hash);
            if (!index) return std::nullopt;
            T* ptr = _entries[*index].value.get();
            if (ptr == nullptr) return std::nullopt;
            return std::forward<Fn>(fn)(*ptr);
        });
    }

    void Insert(uint64_t hash, std::unique_ptr<T> asset) {
        if (!asset) return;
        std::unique_ptr<T> dropped;
        Lock(_mutex, [&] {
            if (const auto index = _keyToIndex.Find(hash)) {
                if (_entries[*index].value) {
                    if constexpr (RetainReplaced) {
                        _retired.push_back(std::move(_entries[*index].value));
                    } else {
                        dropped = std::move(_entries[*index].value);
                    }
                }
                _entries[*index].value = std::move(asset);
                return;
            }
            const size_t newIndex = _entries.size();
            _entries.push_back(Entry {.key = hash, .value = std::move(asset)});
            _keyToIndex.Insert(hash, newIndex);
        });
    }

    [[nodiscard]] auto Extract(uint64_t hash) noexcept -> std::unique_ptr<T> {
        return Lock(_mutex, [&]() -> std::unique_ptr<T> {
            const auto indexOpt = _keyToIndex.Find(hash);
            if (!indexOpt) return nullptr;
            const size_t       index     = *indexOpt;
            std::unique_ptr<T> extracted = std::move(_entries[index].value);
            const size_t       last      = _entries.size() - 1;
            if (index != last) {
                _entries[index] = std::move(_entries[last]);
                _keyToIndex.Insert(_entries[index].key, index);
            }
            _entries.pop_back();
            _keyToIndex.Erase(hash);
            return extracted;
        });
    }

    void Clear() noexcept {
        std::vector<Entry>              oldEntries;
        std::vector<std::unique_ptr<T>> oldRetired;
        Lock(_mutex, [&] {
            _keyToIndex.Clear();
            oldEntries = std::move(_entries);
            oldRetired = std::move(_retired);
        });
    }

  private:
    struct Entry {
        uint64_t           key = 0;
        std::unique_ptr<T> value;
    };

    mutable Mutex                   _mutex;
    std::vector<Entry>              _entries;
    HashMap<uint64_t, size_t>       _keyToIndex;
    std::vector<std::unique_ptr<T>> _retired;
};

} // namespace ZHLN::Assets
