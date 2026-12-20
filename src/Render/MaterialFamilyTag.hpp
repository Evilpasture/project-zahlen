// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <concepts>
#include <cstddef>
#include <tuple>
#include <utility>

// Which pass contract a material's pipelines are built for. A type rather than an
// enum, for the same reason the queue roles are types: it is only ever a template
// argument. The one place it used to become a runtime value -- the variant index,
// which multiplied the family by the geometry path -- only wanted a stride, and
// the tag states that stride itself.
namespace ZHLN::Renderer::MaterialFamilies {

// `blend_variants` is what the family permits, named as the permission rather than
// as a family identity: the deferred contract writes one opaque surface, so it has
// exactly one variant, and the forward contract is the translucent set.
struct Deferred {
    static constexpr size_t index          = 0;
    static constexpr bool   blend_variants = false;
};

struct Forward {
    static constexpr size_t index          = 1;
    static constexpr bool   blend_variants = true;
};

// Which families exist is stated once, here. The family count and the variant
// stride are read off this list instead of being a literal with a static_assert
// underneath it: adding a family is adding it below.
using List = std::tuple<Deferred, Forward>;

// Each tag's index has to be its position in that list, because the variant index
// multiplies by it.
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
