// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/Core/FixedArray.hpp
//
// Standard-layout, trivially copyable fixed-size array outside namespace std.
// Used in ABI-crossing structs so the static COM ABI audit can reject every
// class or union from namespace std without carving out std::array.

#include <compare>
#include <concepts>
#include <cstddef>
#include <type_traits>
#include <utility>

namespace ZHLN {

template <typename T, std::size_t N>
struct FixedArray {
    static_assert(N > 0, "FixedArray requires N > 0.");
    T _elems[N];

    using value_type      = T;
    using size_type       = std::size_t;
    using difference_type = std::ptrdiff_t;
    using reference       = T&;
    using const_reference = const T&;
    using pointer         = T*;
    using const_pointer   = const T*;
    using iterator        = T*;
    using const_iterator  = const T*;

    [[nodiscard]] constexpr auto data() noexcept -> T* {
        return _elems;
    }
    [[nodiscard]] constexpr auto data() const noexcept -> const T* {
        return _elems;
    }

    [[nodiscard]] static constexpr auto size() noexcept -> std::size_t {
        return N;
    }
    [[nodiscard]] static constexpr auto empty() noexcept -> bool {
        return N == 0;
    }

    [[nodiscard]] constexpr auto operator[](std::size_t i) noexcept -> T& {
        return _elems[i];
    }
    [[nodiscard]] constexpr auto operator[](std::size_t i) const noexcept -> const T& {
        return _elems[i];
    }

    [[nodiscard]] constexpr auto front() noexcept -> T& {
        return _elems[0];
    }
    [[nodiscard]] constexpr auto front() const noexcept -> const T& {
        return _elems[0];
    }
    [[nodiscard]] constexpr auto back() noexcept -> T& {
        return _elems[N - 1];
    }
    [[nodiscard]] constexpr auto back() const noexcept -> const T& {
        return _elems[N - 1];
    }

    [[nodiscard]] constexpr auto begin() noexcept -> T* {
        return _elems;
    }
    [[nodiscard]] constexpr auto begin() const noexcept -> const T* {
        return _elems;
    }
    [[nodiscard]] constexpr auto end() noexcept -> T* {
        return _elems + N;
    }
    [[nodiscard]] constexpr auto end() const noexcept -> const T* {
        return _elems + N;
    }
    [[nodiscard]] constexpr auto cbegin() const noexcept -> const T* {
        return _elems;
    }
    [[nodiscard]] constexpr auto cend() const noexcept -> const T* {
        return _elems + N;
    }

    constexpr void fill(const T& value) noexcept {
        for (std::size_t i = 0; i < N; ++i) {
            _elems[i] = value;
        }
    }

    constexpr auto operator==(const FixedArray& other) const noexcept -> bool
        requires requires(const T& a, const T& b) { { a == b } -> std::convertible_to<bool>; }
    {
        for (std::size_t i = 0; i < N; ++i) {
            if (!(_elems[i] == other._elems[i])) {
                return false;
            }
        }
        return true;
    }

    constexpr auto operator<=>(const FixedArray& other) const noexcept
        requires std::three_way_comparable<T>
    {
        for (std::size_t i = 0; i < N; ++i) {
            if (auto cmp = _elems[i] <=> other._elems[i]; cmp != 0) {
                return cmp;
            }
        }
        return static_cast<std::compare_three_way_result_t<T>>(std::strong_ordering::equal);
    }
};

template <typename T>
struct IsFixedArray : std::false_type {};

template <typename T, std::size_t N>
struct IsFixedArray<FixedArray<T, N>> : std::true_type {};

} // namespace ZHLN

namespace std {

template <typename T, std::size_t N>
struct tuple_size<ZHLN::FixedArray<T, N>> : integral_constant<std::size_t, N> {};

template <std::size_t I, typename T, std::size_t N>
struct tuple_element<I, ZHLN::FixedArray<T, N>> {
    static_assert(I < N, "FixedArray tuple_element index out of range.");
    using type = T;
};

} // namespace std
