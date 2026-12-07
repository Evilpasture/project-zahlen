// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/ECS/ComponentSlice.hpp
//
// Standard-layout, trivially copyable borrowed view over one ECS SparseSet's
// contiguous dense storage and sparse entity-index table, plus pure-data
// smallest-driver dense-intersection helpers shared between internal
// `ECS::Query` (src/ecs/SystemParameters.hpp) and consumer-side `COM::Query`
// (toolkit/Toolkit/ECS/Query.hpp).
//
// COM-free by design: safe to include from both internal `src/ecs/` and public
// `include/Zahlen/COM/` / `toolkit/Toolkit/ECS/`.
//
// Lifetime: a ComponentSlice borrows raw pointers into ECS storage and is
// valid ONLY inside the active system invocation or until the next structural
// mutation (Create/Attach/Detach/Despawn). Never retain across frames.

#include <Zahlen/ECS/Entity.hpp>

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <tuple>
#include <type_traits>
#include <utility>

namespace ZHLN::ECS {

struct ComponentSlice {
    static constexpr uint32_t kInvalidDense = 0xFFFFFFFFu;

    const Entity*   entities       = nullptr; // dense entity array [0, count)
    void*           data           = nullptr; // dense component bytes [0, count * stride); const when readOnly
    const uint32_t* sparse         = nullptr; // sparse entity-index table [0, sparseCapacity)
    uint32_t        sparseCapacity = 0;
    uint32_t        count          = 0;
    uint32_t        stride         = 0; // sizeof(T)
    bool            readOnly       = true;

    [[nodiscard]] constexpr auto FindDenseIndex(Entity entity) const noexcept -> uint32_t {
        if (entity.index >= sparseCapacity || sparse == nullptr || entities == nullptr) {
            return kInvalidDense;
        }
        const uint32_t dense = sparse[entity.index];
        if (dense >= count || entities[dense] != entity) {
            return kInvalidDense;
        }
        return dense;
    }

    template <typename T>
    [[nodiscard]] auto Values() const noexcept -> std::span<const T> {
        if (count == 0 || data == nullptr || stride != sizeof(T)) {
            return {};
        }
        return std::span<const T>(static_cast<const T*>(data), count);
    }

    template <typename T>
    [[nodiscard]] auto MutableValues() const noexcept -> std::span<T> {
        if (readOnly || count == 0 || data == nullptr || stride != sizeof(T)) {
            return {};
        }
        return std::span<T>(static_cast<T*>(data), count);
    }

    [[nodiscard]] constexpr auto Entities() const noexcept -> std::span<const Entity> {
        if (count == 0 || entities == nullptr) {
            return {};
        }
        return std::span<const Entity>(entities, count);
    }
};

static_assert(std::is_standard_layout_v<ComponentSlice> && std::is_trivially_copyable_v<ComponentSlice>);

namespace TemplatedDetail {

template <typename... ElemTypes>
[[nodiscard]] constexpr auto SlicesValidFor(const std::array<ComponentSlice, sizeof...(ElemTypes)>& slices) noexcept -> bool {
    bool valid = true;
    auto check = [&]<std::size_t I>() noexcept {
        using Elem    = std::tuple_element_t<I, std::tuple<ElemTypes...>>;
        using Bare    = std::remove_const_t<Elem>;
        const auto& s = slices[I];
        if (s.count == 0 || s.data == nullptr || s.entities == nullptr || s.stride != sizeof(Bare)) {
            valid = false;
            return;
        }
        if constexpr (!std::is_const_v<Elem>) {
            if (s.readOnly) {
                valid = false;
            }
        }
    };
    [&]<std::size_t... Is>(std::index_sequence<Is...>) noexcept { (check.template operator()<Is>(), ...); }(
        std::make_index_sequence<sizeof...(ElemTypes)> {}
    );
    return valid;
}

template <typename Fn, typename... Refs>
void InvokeSliceCallback(Fn& fn, Entity entity, Refs&&... refs) {
    if constexpr (std::invocable<Fn&, Entity, Refs...>) {
        std::invoke(fn, entity, std::forward<Refs>(refs)...);
    } else {
        std::invoke(fn, std::forward<Refs>(refs)...);
    }
}

template <std::size_t Driver, typename Fn, typename... ElemTypes, std::size_t... Is>
void IterateSliceDriver(
    const std::array<ComponentSlice, sizeof...(ElemTypes)>& slices,
    Fn&                                                     fn,
    std::index_sequence<Is...>
) {
    using ElemTuple               = std::tuple<ElemTypes...>;
    const auto&    driver         = slices[Driver];
    const Entity*  driverEntities = driver.entities;
    const uint32_t count          = driver.count;

    for (uint32_t i = 0; i < count; ++i) {
        const Entity                              entity = driverEntities[i];
        std::array<uint32_t, sizeof...(ElemTypes)> indices {};
        auto probe = [&]<std::size_t S>() noexcept -> bool {
            if constexpr (S == Driver) {
                indices[S] = i;
                return true;
            } else {
                const uint32_t d = slices[S].FindDenseIndex(entity);
                indices[S]       = d;
                return d != ComponentSlice::kInvalidDense;
            }
        };
        if ((probe.template operator()<Is>() && ...)) {
            InvokeSliceCallback(
                fn,
                entity,
                static_cast<std::tuple_element_t<Is, ElemTuple>*>(slices[Is].data)[indices[Is]]...
            );
        }
    }
}

} // namespace TemplatedDetail

template <std::size_t N>
    requires (N >= 1)
[[nodiscard]] constexpr auto SmallestSliceIndex(const std::array<ComponentSlice, N>& slices) noexcept -> std::size_t {
    std::size_t best      = 0;
    uint32_t    bestCount = slices[0].count;
    for (std::size_t i = 1; i < N; ++i) {
        if (slices[i].count < bestCount) {
            bestCount = slices[i].count;
            best      = i;
        }
    }
    return best;
}

template <typename... ElemTypes>
    requires (sizeof...(ElemTypes) >= 1)
[[nodiscard]] auto ContainsSliceIntersection(
    const std::array<ComponentSlice, sizeof...(ElemTypes)>& slices,
    Entity                                                  entity
) noexcept -> bool {
    if (!entity.IsValid() || !TemplatedDetail::SlicesValidFor<ElemTypes...>(slices)) {
        return false;
    }
    for (std::size_t i = 0; i < sizeof...(ElemTypes); ++i) {
        if (slices[i].FindDenseIndex(entity) == ComponentSlice::kInvalidDense) {
            return false;
        }
    }
    return true;
}

template <typename... ElemTypes>
    requires (sizeof...(ElemTypes) >= 1)
[[nodiscard]] auto CountSliceIntersection(
    const std::array<ComponentSlice, sizeof...(ElemTypes)>& slices
) noexcept -> std::size_t {
    if (!TemplatedDetail::SlicesValidFor<ElemTypes...>(slices)) {
        return 0;
    }
    if constexpr (sizeof...(ElemTypes) == 1) {
        return slices[0].count;
    } else {
        const std::size_t driverIdx = SmallestSliceIndex(slices);
        const auto&       driver    = slices[driverIdx];
        std::size_t       matched   = 0;
        for (uint32_t i = 0; i < driver.count; ++i) {
            const Entity e   = driver.entities[i];
            bool         has = true;
            for (std::size_t s = 0; s < sizeof...(ElemTypes); ++s) {
                if (s != driverIdx && slices[s].FindDenseIndex(e) == ComponentSlice::kInvalidDense) {
                    has = false;
                    break;
                }
            }
            if (has) {
                ++matched;
            }
        }
        return matched;
    }
}

template <typename... ElemTypes, typename Fn>
    requires (
        sizeof...(ElemTypes) >= 1 &&
        (std::invocable<Fn&, Entity, ElemTypes&...> || std::invocable<Fn&, ElemTypes&...>)
    )
auto VisitSliceIntersection(
    const std::array<ComponentSlice, sizeof...(ElemTypes)>& slices,
    Entity                                                  entity,
    Fn&&                                                    fn
) -> bool {
    if (!entity.IsValid() || !TemplatedDetail::SlicesValidFor<ElemTypes...>(slices)) {
        return false;
    }
    std::array<uint32_t, sizeof...(ElemTypes)> indices {};
    for (std::size_t i = 0; i < sizeof...(ElemTypes); ++i) {
        const uint32_t dense = slices[i].FindDenseIndex(entity);
        if (dense == ComponentSlice::kInvalidDense) {
            return false;
        }
        indices[i] = dense;
    }
    using ElemTuple = std::tuple<ElemTypes...>;
    [&]<std::size_t... Is>(std::index_sequence<Is...>) {
        TemplatedDetail::InvokeSliceCallback(
            fn,
            entity,
            static_cast<std::tuple_element_t<Is, ElemTuple>*>(slices[Is].data)[indices[Is]]...
        );
    }(std::make_index_sequence<sizeof...(ElemTypes)> {});
    return true;
}

// Drives dense-array intersection from the smallest component pool with O(1)
// sparse lookups into sibling pools. Single-component calls iterate linearly
// with zero sparse lookups.
template <typename... ElemTypes, typename Fn>
    requires (
        sizeof...(ElemTypes) >= 1 &&
        (std::invocable<Fn&, Entity, ElemTypes&...> || std::invocable<Fn&, ElemTypes&...>)
    )
void ForEachSliceIntersection(
    const std::array<ComponentSlice, sizeof...(ElemTypes)>& slices,
    Fn&&                                                    fn
) {
    if (!TemplatedDetail::SlicesValidFor<ElemTypes...>(slices)) {
        return;
    }
    if constexpr (sizeof...(ElemTypes) == 1) {
        using Elem0            = std::tuple_element_t<0, std::tuple<ElemTypes...>>;
        const auto&    s0      = slices[0];
        auto*          ptr0    = static_cast<Elem0*>(s0.data);
        const Entity*  ents    = s0.entities;
        const uint32_t count   = s0.count;
        for (uint32_t i = 0; i < count; ++i) {
            TemplatedDetail::InvokeSliceCallback(fn, ents[i], ptr0[i]);
        }
    } else {
        const std::size_t driverIdx = SmallestSliceIndex(slices);
        [&]<std::size_t... Is>(std::index_sequence<Is...> seq) {
            (void)(((driverIdx == Is)
                        ? (TemplatedDetail::IterateSliceDriver<Is, Fn, ElemTypes...>(slices, fn, seq), true)
                        : false) ||
                   ...);
        }(std::make_index_sequence<sizeof...(ElemTypes)> {});
    }
}

} // namespace ZHLN::ECS
