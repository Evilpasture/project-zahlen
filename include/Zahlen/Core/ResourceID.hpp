// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <type_traits>

namespace ZHLN {

namespace TemplatedDetail {
template <typename T>
constexpr auto AppendResourceID(char* buf, size_t max_len, const T& val, int base, bool uppercase) noexcept -> size_t;
} // namespace TemplatedDetail

// Strongly-typed opaque 64-bit resource handle. Zero is the universal invalid
// sentinel across every subsystem. `_raw` is private with no public getter or
// conversion backdoor; only the Tag's owning subsystem (via `friend Tag`),
// `std::hash`, `std::formatter`, and `FormatTo` can inspect `_raw`.
template <typename Tag, uint64_t InvalidValue = 0>
class ResourceID {
    static_assert(InvalidValue == 0, "All ResourceIDs use 0 as the universal invalid sentinel.");

  public:
    constexpr ResourceID() noexcept = default;
    constexpr explicit ResourceID(uint64_t raw) noexcept : _raw(raw) {}

    [[nodiscard]] constexpr auto IsValid() const noexcept -> bool {
        return _raw != 0;
    }

    [[nodiscard]] constexpr explicit operator bool() const noexcept {
        return IsValid();
    }

    constexpr auto operator<=>(const ResourceID&) const noexcept = default;

  private:
    friend Tag;
    friend struct std::hash<ResourceID<Tag, InvalidValue>>;
    friend struct std::formatter<ResourceID<Tag, InvalidValue>, char>;
    template <typename T>
    friend constexpr auto TemplatedDetail::AppendResourceID(char* buf, size_t max_len, const T& val, int base, bool uppercase) noexcept -> size_t;

    uint64_t _raw = 0;
};

template <typename T>
inline constexpr bool IsResourceID = false;

template <typename Tag, uint64_t InvalidValue>
inline constexpr bool IsResourceID<ResourceID<Tag, InvalidValue>> = true;

} // namespace ZHLN

template <typename Tag, uint64_t InvalidValue>
struct std::hash<ZHLN::ResourceID<Tag, InvalidValue>> {
    [[nodiscard]] constexpr auto operator()(ZHLN::ResourceID<Tag, InvalidValue> id) const noexcept -> std::size_t {
        return std::hash<uint64_t> {}(id._raw);
    }
};

template <typename Tag, uint64_t InvalidValue>
struct std::formatter<ZHLN::ResourceID<Tag, InvalidValue>, char> : std::formatter<uint64_t, char> {
    template <typename FormatContext>
    auto format(ZHLN::ResourceID<Tag, InvalidValue> id, FormatContext& ctx) const {
        return std::formatter<uint64_t, char>::format(id._raw, ctx);
    }
};
