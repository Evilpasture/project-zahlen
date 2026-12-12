// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/ECS/Query.hpp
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
#include <functional>
#include <limits>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

namespace ZHLN {

template <typename T>
struct Without {};

namespace TemplatedDetail {

template <typename Param>
struct QueryTerm;

template <FixedComponent T>
struct QueryTerm<T&> {
    using Type = T;
    using Arg = T&;
    using Slice = T;
    static constexpr bool writable = true;
    static constexpr bool required = true;
};

template <FixedComponent T>
struct QueryTerm<const T&> {
    using Type = T;
    using Arg = const T&;
    using Slice = const T;
    static constexpr bool writable = false;
    static constexpr bool required = true;
};

template <FixedComponent T>
struct QueryTerm<T*> {
    using Type = T;
    using Arg = T*;
    using Slice = T;
    static constexpr bool writable = true;
    static constexpr bool required = false;
};

template <FixedComponent T>
struct QueryTerm<const T*> {
    using Type = T;
    using Arg = const T*;
    using Slice = const T;
    static constexpr bool writable = false;
    static constexpr bool required = false;
};

template <FixedComponent T>
struct QueryTerm<Without<T>> {
    using Type = std::remove_cv_t<T>;
    using Slice = const Type;
    static constexpr bool writable = false;
    static constexpr bool required = false;
    static constexpr bool filter = true;
};

template <typename Param>
concept HasArg = requires { typename QueryTerm<Param>::Arg; };

template <typename... Params>
consteval auto QueryHasConflictingComponents() noexcept -> bool {
    constexpr std::size_t n = sizeof...(Params);
    constexpr std::array<std::string_view, n> names {Reflect::CanonicalTypeName<typename QueryTerm<Params>::Type>()...};
    constexpr std::array<bool, n>             writable {QueryTerm<Params>::writable...};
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
    using Term = QueryTerm<Param>;
    using Type = typename Term::Type;
    return System::ComponentAccess {
        .typeName   = Reflect::CanonicalTypeName<Type>(),
        .size       = static_cast<uint32_t>(sizeof(Type)),
        .alignment  = static_cast<uint32_t>(alignof(Type)),
        .layoutHash = Reflect::LayoutHash<Type>(),
        .writable   = Term::writable,
    };
}

template <typename Fn, typename... Args>
void InvokeQueryCallback(Fn& fn, Entity entity, Args&&... args) {
    if constexpr (std::invocable<Fn&, Entity, Args...>) {
        std::invoke(fn, entity, std::forward<Args>(args)...);
    } else {
        std::invoke(fn, std::forward<Args>(args)...);
    }
}

} // namespace TemplatedDetail

template <typename... Params>
    requires (sizeof...(Params) >= 1)
class Query {
  private:
    using ParamTuple = std::tuple<Params...>;
    template <std::size_t I>
    using TermAt = TemplatedDetail::QueryTerm<std::tuple_element_t<I, ParamTuple>>;
    static constexpr std::size_t kRequiredCount =
        (std::size_t {0} + ... + (TemplatedDetail::QueryTerm<Params>::required ? 1u : 0u));
    static constexpr std::array<bool, sizeof...(Params)> kRequired {
        TemplatedDetail::QueryTerm<Params>::required...
    };
    static constexpr std::array<std::size_t, sizeof...(Params)> kSizes {
        sizeof(typename TemplatedDetail::QueryTerm<Params>::Type)...
    };
    static constexpr std::array<bool, sizeof...(Params)> kWritable {
        TemplatedDetail::QueryTerm<Params>::writable...
    };

  public:
    static constexpr std::size_t kComponentCount = sizeof...(Params);

    static_assert(kRequiredCount > 0, "A query needs at least one required component to drive iteration.");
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
            using Slice = typename TemplatedDetail::QueryTerm<Param>::Slice;
            const auto res = entities.Slice<Slice>();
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

    // All query forms share one smallest-required-pool traversal. Param traits
    // compile away optional access and exclusion branches when unused.
    template <typename Fn>
    void Each(Fn&& fn) const noexcept {
        const std::size_t driver = SmallestRequiredSliceIndex();
        if (driver == kComponentCount || !SliceValid(driver)) {
            return;
        }
        auto& callback = fn;
        const auto& slice = _slices[driver];
        for (uint32_t i = 0; i < slice.count; ++i) {
            (void)InvokeExtended(slice.entities[i], callback);
        }
    }

    template <typename Fn>
    void EachWithEntity(Fn&& fn) const noexcept {
        Each(std::forward<Fn>(fn));
    }

    template <typename Fn>
    auto Visit(Entity entity, Fn&& fn) const noexcept -> bool {
        return InvokeExtended(entity, fn);
    }

    [[nodiscard]] auto Contains(Entity entity) const noexcept -> bool {
        return Matches(entity);
    }

    [[nodiscard]] auto Count() const noexcept -> std::size_t {
        const std::size_t driver = SmallestRequiredSliceIndex();
        if (driver == kComponentCount || !SliceValid(driver)) {
            return 0;
        }
        const auto& slice = _slices[driver];
        std::size_t matched = 0;
        for (uint32_t i = 0; i < slice.count; ++i) {
            if (Matches(slice.entities[i])) {
                ++matched;
            }
        }
        return matched;
    }

    [[nodiscard]] auto Empty() const noexcept -> bool {
        return Count() == 0;
    }

  private:
    [[nodiscard]] auto SliceValid(std::size_t index) const noexcept -> bool {
        const auto& slice = _slices[index];
        if (slice.stride != kSizes[index]) return false;
        if (slice.count == 0) return true;
        return slice.data != nullptr && slice.entities != nullptr && slice.sparse != nullptr &&
               (!kWritable[index] || !slice.readOnly);
    }

    [[nodiscard]] auto AllSlicesValid() const noexcept -> bool {
        for (std::size_t i = 0; i < kComponentCount; ++i) {
            if (!SliceValid(i)) return false;
        }
        return true;
    }

    template <std::size_t I>
    [[nodiscard]] auto MatchesParam(Entity entity) const noexcept -> bool {
        using Term = TermAt<I>;
        if constexpr (requires { Term::filter; }) {
            return _slices[I].FindDenseIndex(entity) == ComponentSlice::kInvalidDense;
        } else if constexpr (!Term::required) {
            return true;
        } else {
            return _slices[I].FindDenseIndex(entity) != ComponentSlice::kInvalidDense;
        }
    }

    [[nodiscard]] auto Matches(Entity entity) const noexcept -> bool {
        if (!entity.IsValid() || !AllSlicesValid()) return false;
        bool matched = true;
        [&]<std::size_t... Is>(std::index_sequence<Is...>) noexcept {
            ((matched = matched && MatchesParam<Is>(entity)), ...);
        }(std::make_index_sequence<kComponentCount> {});
        return matched;
    }

    [[nodiscard]] auto SmallestRequiredSliceIndex() const noexcept -> std::size_t {
        std::size_t driver = kComponentCount;
        uint32_t best = std::numeric_limits<uint32_t>::max();
        for (std::size_t i = 0; i < kComponentCount; ++i) {
            if (kRequired[i] && _slices[i].count < best) {
                driver = i;
                best = _slices[i].count;
            }
        }
        return driver;
    }

    template <std::size_t I>
    [[nodiscard]] auto CallbackArgument(Entity entity) const noexcept {
        using Param = std::tuple_element_t<I, ParamTuple>;
        using Term = TermAt<I>;
        if constexpr (!TemplatedDetail::HasArg<Param>) {
            return std::tuple<> {};
        } else {
            using Arg = typename Term::Arg;
            const auto dense = _slices[I].FindDenseIndex(entity);
            if constexpr (Term::required) {
                using Pointer = std::add_pointer_t<std::remove_reference_t<Arg>>;
                Pointer pointer = nullptr;
                if (dense != ComponentSlice::kInvalidDense && _slices[I].data != nullptr) {
                    pointer = static_cast<Pointer>(_slices[I].data) + dense;
                }
                return std::tuple<Arg> {*pointer};
            } else {
                using Pointer = Arg;
                Pointer pointer = nullptr;
                if (dense != ComponentSlice::kInvalidDense && _slices[I].data != nullptr) {
                    pointer = static_cast<Pointer>(_slices[I].data) + dense;
                }
                return std::tuple<Arg> {pointer};
            }
        }
    }

    template <typename Fn>
    auto InvokeExtended(Entity entity, Fn& fn) const noexcept -> bool {
        if (!Matches(entity)) return false;
        auto arguments = [&]<std::size_t... Is>(std::index_sequence<Is...>) {
            return std::tuple_cat(CallbackArgument<Is>(entity)...);
        }(std::make_index_sequence<kComponentCount> {});
        std::apply([&](auto&&... args) {
            TemplatedDetail::InvokeQueryCallback(fn, entity, std::forward<decltype(args)>(args)...);
        }, std::move(arguments));
        return true;
    }

    std::array<ComponentSlice, kComponentCount> _slices {};
};

} // namespace ZHLN
