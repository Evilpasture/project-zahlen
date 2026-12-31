// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <concepts>
#include <cstddef>
#include <tuple>
#include <utility>

namespace ZHLN::Renderer::MaterialFamilies {

struct Deferred {
    static constexpr size_t index          = 0;
    static constexpr bool   blend_variants = false;
};

struct Forward {
    static constexpr size_t index          = 1;
    static constexpr bool   blend_variants = true;
};

using List = std::tuple<Deferred, Forward>;

// Each tag's index must be its position in List: variant indices multiply by it.
[[nodiscard]] consteval auto IndicesArePositions() noexcept -> bool {
    return []<size_t... I>(std::index_sequence<I...>) consteval {
        return ((std::tuple_element_t<I, List>::index == I) && ...);
    }(std::make_index_sequence<std::tuple_size_v<List>> {});
}

static_assert(
    IndicesArePositions(), "a family tag's index is its position in MaterialFamilies::List; the variant stride follows that order"
);

} // namespace ZHLN::Renderer::MaterialFamilies

namespace ZHLN::Renderer {

template <typename T>
concept MaterialFamilyTag = std::same_as<T, MaterialFamilies::Deferred> || std::same_as<T, MaterialFamilies::Forward>;

} // namespace ZHLN::Renderer
