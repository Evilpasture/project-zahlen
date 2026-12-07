// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Toolkit/ECS/Query.hpp
//
// Zero-overhead, header-only dense ECS query helper compiled strictly in the
// consumer's translation unit over borrowed COM::ComponentSlice spans.
//
// - Single-component queries iterate the contiguous dense array linearly with
//   no sparse lookups and no virtual calls.
// - Multi-component queries automatically drive iteration from the smallest
//   component pool and perform inline O(1) sparse lookups into the remaining
//   pools.
// - `const T&` (or `const T`) requests a read-only slice; `T&` (or `T`)
//   requests a writable slice. Conflicting overlapping component accesses
//   within one Query<...> are rejected at compile time.
//
// Lifetime: a Query<...> borrows raw pointers into ECS SparseSet buffers and
// is valid ONLY inside the scheduled system callback that received it (or
// until the next structural mutation when created via Query::From). Never
// store or return a Query across frames.

#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/ISystemScheduler.hpp>
#include <Zahlen/Core/Reflection/CanonicalName.hpp>
#include <Zahlen/Core/Reflection/LayoutHash.hpp>
#include <Zahlen/ECS/Entity.hpp>

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

namespace ZHLN {

namespace TemplatedDetail {

template <typename Param>
struct QueryParamInfo {
    using Bare                     = std::remove_cvref_t<Param>;
    static constexpr bool isConst  = std::is_const_v<std::remove_reference_t<Param>>;
    using Reference                = std::conditional_t<isConst, const Bare&, Bare&>;
    using Pointer                  = std::conditional_t<isConst, const Bare*, Bare*>;

    static_assert(FixedComponent<Bare>, "Query component type must be standard-layout and trivially copyable.");
    static_assert(
        !std::is_pointer_v<Bare> && !std::is_rvalue_reference_v<Param>,
        "Query parameters must be value or lvalue reference types (e.g. const A&, B&)."
    );
};

template <typename... Params>
consteval auto QueryHasConflictingComponents() noexcept -> bool {
    constexpr std::size_t n = sizeof...(Params);
    constexpr std::array<std::string_view, n> names {Reflect::CanonicalTypeName<typename QueryParamInfo<Params>::Bare>()...};
    constexpr std::array<bool, n>             writable {(!QueryParamInfo<Params>::isConst)...};
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = i + 1; j < n; ++j) {
            if (names[i] == names[j] && (writable[i] || writable[j])) {
                return true;
            }
        }
    }
    return false;
}

template <typename Param>
consteval auto MakeComponentAccess() noexcept -> System::ComponentAccess {
    using Info = QueryParamInfo<Param>;
    using Bare = typename Info::Bare;
    return System::ComponentAccess {
        .typeName   = Reflect::CanonicalTypeName<Bare>(),
        .size       = static_cast<uint32_t>(sizeof(Bare)),
        .alignment  = static_cast<uint32_t>(alignof(Bare)),
        .layoutHash = Reflect::LayoutHash<Bare>(),
        .writable   = !Info::isConst,
    };
}

} // namespace TemplatedDetail

template <typename... Params>
    requires (sizeof...(Params) >= 1)
class Query {
  public:
    static constexpr std::size_t kComponentCount = sizeof...(Params);

    static_assert(
        !TemplatedDetail::QueryHasConflictingComponents<Params...>(),
        "Query declares conflicting writable/overlapping access to the same component type."
    );

    constexpr Query() noexcept = default;

    explicit constexpr Query(const std::array<ComponentSlice, kComponentCount>& slices) noexcept : _slices(slices) {}

    // Borrows slices from `entities` using `Slice`. Valid until the next
    // structural ECS mutation (Create/Attach/Detach/Despawn).
    [[nodiscard]] static auto From(const IEntities& entities) noexcept -> COM::Result<Query> {
        std::array<ComponentSlice, kComponentCount> slices {};
        COM::Error                                       firstError = COM::Error::InvalidArgument;
        bool                                        ok         = true;
        auto borrowOne = [&]<std::size_t I>() noexcept {
            if (!ok) {
                return;
            }
            using Param = std::tuple_element_t<I, std::tuple<Params...>>;
            using Info  = TemplatedDetail::QueryParamInfo<Param>;
            using ReqT  = std::conditional_t<Info::isConst, const typename Info::Bare, typename Info::Bare>;
            const auto res = entities.Slice<ReqT>();
            if (!res.HasValue()) {
                firstError = res.Error();
                ok         = false;
                return;
            }
            slices[I] = res.Value();
        };
        [&]<std::size_t... Is>(std::index_sequence<Is...>) noexcept { (borrowOne.template operator()<Is>(), ...); }(
            std::make_index_sequence<kComponentCount> {}
        );
        if (!ok) {
            return firstError;
        }
        return Query(slices);
    }

    [[nodiscard]] static auto FromSliceSpan(COM::Span<const ComponentSlice> span, std::size_t offset = 0) noexcept
        -> COM::Result<Query> {
        if (span.data == nullptr) {
            return COM::Error::NullArgument;
        }
        if (offset > span.size || kComponentCount > span.size - offset) {
            return COM::Error::InvalidArgument;
        }
        std::array<ComponentSlice, kComponentCount> slices {};
        for (std::size_t i = 0; i < kComponentCount; ++i) {
            slices[i] = span.data[offset + i];
        }
        return Query(slices);
    }

    [[nodiscard]] static consteval auto Accesses() noexcept -> std::array<System::ComponentAccess, kComponentCount> {
        return {TemplatedDetail::MakeComponentAccess<Params>()...};
    }

    template <std::size_t I>
        requires (I < kComponentCount)
    [[nodiscard]] constexpr auto SliceAt() const noexcept -> const ComponentSlice& {
        return _slices[I];
    }

    // Invokes `fn(Entity, Refs...)` if invocable with a leading Entity, or
    // `fn(Refs...)` otherwise. Delegates directly to the shared pure-data
    // smallest-driver dense-intersection helper in <Zahlen/ECS/ComponentSlice.hpp>.
    template <typename Fn>
        requires (
            std::invocable<Fn&, Entity, typename TemplatedDetail::QueryParamInfo<Params>::Reference...> ||
            std::invocable<Fn&, typename TemplatedDetail::QueryParamInfo<Params>::Reference...>
        )
    void Each(Fn&& fn) const noexcept {
        ECS::ForEachSliceIntersection<std::remove_reference_t<typename TemplatedDetail::QueryParamInfo<Params>::Reference>...>(
            _slices, std::forward<Fn>(fn)
        );
    }

    // Explicit alias matching callback signatures that take a leading Entity.
    template <typename Fn>
        requires std::invocable<Fn&, Entity, typename TemplatedDetail::QueryParamInfo<Params>::Reference...>
    void EachWithEntity(Fn&& fn) const noexcept {
        Each(std::forward<Fn>(fn));
    }

    // Visits a single entity if it owns every queried component. Returns true
    // when invoked.
    template <typename Fn>
        requires (
            std::invocable<Fn&, Entity, typename TemplatedDetail::QueryParamInfo<Params>::Reference...> ||
            std::invocable<Fn&, typename TemplatedDetail::QueryParamInfo<Params>::Reference...>
        )
    auto Visit(Entity entity, Fn&& fn) const noexcept -> bool {
        return ECS::VisitSliceIntersection<std::remove_reference_t<typename TemplatedDetail::QueryParamInfo<Params>::Reference>...>(
            _slices, entity, std::forward<Fn>(fn)
        );
    }

    [[nodiscard]] auto Contains(Entity entity) const noexcept -> bool {
        return ECS::ContainsSliceIntersection<std::remove_reference_t<typename TemplatedDetail::QueryParamInfo<Params>::Reference>...>(
            _slices, entity
        );
    }

    [[nodiscard]] auto Count() const noexcept -> std::size_t {
        return ECS::CountSliceIntersection<std::remove_reference_t<typename TemplatedDetail::QueryParamInfo<Params>::Reference>...>(
            _slices
        );
    }

    [[nodiscard]] auto Empty() const noexcept -> bool {
        return Count() == 0;
    }

  private:
    std::array<ComponentSlice, kComponentCount> _slices {};
};

} // namespace ZHLN
