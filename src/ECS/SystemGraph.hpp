// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Common.h>
#include <Core/Arena.hpp>
#include <Zahlen/Core/Math.hpp>
#include <Zahlen/Core/Reflection/Services.hpp>
#include <Zahlen/Core/Reflection/TypeKey.hpp>
#include <Core/SoA.hpp>
#include <Engine/Frame.hpp>
#include <Zahlen/Log.hpp>
#include <Zahlen/Threading/TaskSystem.hpp>
#include <ECS/Carrier.hpp>
#include <ECS/EntityCommandBuffer.hpp>
#include <ECS/ExtensionServices.hpp>
#include <ECS/SystemAccess.hpp>
#include <ECS/SystemParameters.hpp>
#include <ECS/SystemSignature.hpp>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <string>
#include <new>
#include <ranges>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace ZHLN::ECS {

class Inspection;

// Is this service one that only a capability may hand out? A graph node names
// the capability and not the object behind it, so the extension store is not a
// way around the bundle it was given.
template <typename T>
inline constexpr bool IsWithheld = IsWithheldService<std::remove_cv_t<std::remove_pointer_t<std::remove_cvref_t<T>>>>::value;

template <typename T>
inline constexpr bool IsUnscheduledWorldAccess =
    std::is_same_v<std::remove_cv_t<std::remove_pointer_t<std::remove_cvref_t<T>>>, Registry> ||
    std::is_same_v<std::remove_cv_t<std::remove_pointer_t<std::remove_cvref_t<T>>>, Inspection>;

// What the core hands a node's function: the carrier the graph was executed with,
// and the storage this node owns. One of these is built per invocation on the
// invoking thread's stack -- the carrier itself is shared by every node, so
// per-node state cannot live on it without racing.
//
// The erased function pointer still takes a single `void*`, and a hand-built
// SystemInfo whose function ignores its argument is unaffected.
struct SystemCall {
    void*                                 carrier   = nullptr;
    void*                local     = nullptr;
    const LocalSlotDesc* slots     = nullptr;
    size_t               slotCount = 0;
    EntityCommandBuffer*                  ecb       = nullptr;
    SparseSet* const*                     querySets = nullptr;
    void*                                 userData  = nullptr;
};

// Parameters are deliberately matched by *exact* type. In particular a plain
// float cannot accidentally select dt instead of alpha, and a Res/Query
// reference cannot bind to a short-lived resolved value.
//
// The primary template resolves a *service by its type*: a system asking for
// `Camera` or `VisibilityState` gets the bundle member of that type. It is
// constrained on the bundle actually providing one, so a graph that offers no
// such service cannot resolve the parameter -- and the resolver not being
// callable is what lets AddSystem<SystemFn>() say so while compiling.
template <typename Param>
struct ParameterResolver {
    template <typename CarrierType>
        requires(Reflect::BundleProvides<Param, typename CarrierType::Services>())
    static auto Resolve(CarrierType& carrier) noexcept -> Param {
        Param* service = Reflect::FindService<Param>(carrier.services);
        // Unreachable: the constraint above is answered by the same member list
        // this walk reads, so a bundle that provides Param always finds it.
        ZHLN::Assert(service != nullptr, "System service is missing from the bundle it was resolved against");
        return *service;
    }
};

template <typename... Comps>
struct ParameterResolver<Query<Comps...>> {
    template <typename CarrierType>
    static auto Resolve(CarrierType& carrier) noexcept -> Query<Comps...> {
        return Query<Comps...>(carrier.registry);
    }
};

template <typename... Comps>
struct ParameterResolver<ExclusiveQuery<Comps...>> {
    template <typename CarrierType>
    static auto Resolve(CarrierType& carrier) noexcept -> ExclusiveQuery<Comps...> {
        return ExclusiveQuery<Comps...>(carrier.registry);
    }
};

// A graph never hands systems the raw registry, even if a service bundle
// happens to contain one. Structural work uses an exclusive query or ECB.
template <> struct ParameterResolver<Registry&> {};
template <> struct ParameterResolver<const Registry&> {};

template <>
struct ParameterResolver<EntityCommandBuffer&> {
    template <typename CarrierType>
    static auto Resolve(CarrierType& carrier) noexcept -> EntityCommandBuffer& {
        ZHLN::Assert(carrier.ecb != nullptr, "EntityCommandBuffer& in a system whose node allocated no command buffer");
        return *carrier.ecb;
    }
};

template <>
struct ParameterResolver<FrameDt> {
    template <typename CarrierType>
    static auto Resolve(CarrierType& carrier) noexcept -> FrameDt {
        return carrier.frame.dt;
    }
};

template <>
struct ParameterResolver<FrameAlpha> {
    template <typename CarrierType>
    static auto Resolve(CarrierType& carrier) noexcept -> FrameAlpha {
        return carrier.frame.alpha;
    }
};

template <>
struct ParameterResolver<FrameIndex> {
    template <typename CarrierType>
    static auto Resolve(CarrierType& carrier) noexcept -> FrameIndex {
        return carrier.frame.frame;
    }
};

template <typename T>
struct ParameterResolver<Res<T>> {
    template <typename CarrierType>
        requires(!IsUnscheduledWorldAccess<T> &&
                 (Reflect::BundleProvides<T, typename CarrierType::Services>() ||
                  (!IsWithheld<T> && Reflect::BundleProvides<ExtensionServices, typename CarrierType::Services>())))
    static auto Resolve(CarrierType& carrier) noexcept -> Res<T> {
        if constexpr (Reflect::BundleProvides<T, typename CarrierType::Services>()) {
            return {Reflect::FindService<T>(carrier.services)};
        } else {
            const auto* extensions = Reflect::FindService<ExtensionServices>(carrier.services);
            ZHLN::Assert(extensions != nullptr, "ExtensionServices missing from service bundle");
            auto found = extensions->template Get<T>();
            ZHLN::Assert(found.has_value(), "System requested Res<T> for an extension service that was not installed");
            return {std::addressof(*found)};
        }
    }
};

template <typename T>
struct ParameterResolver<ResMut<T>> {
    template <typename CarrierType>
        requires(!IsUnscheduledWorldAccess<T> &&
                 (Reflect::BundleProvides<T, typename CarrierType::Services>() ||
                  (!IsWithheld<T> && Reflect::BundleProvides<ExtensionServices, typename CarrierType::Services>())))
    static auto Resolve(CarrierType& carrier) noexcept -> ResMut<T> {
        if constexpr (Reflect::BundleProvides<T, typename CarrierType::Services>()) {
            return {Reflect::FindService<T>(carrier.services)};
        } else {
            auto* extensions = Reflect::FindService<ExtensionServices>(carrier.services);
            ZHLN::Assert(extensions != nullptr, "ExtensionServices missing from service bundle");
            auto found = extensions->template Get<T>();
            ZHLN::Assert(found.has_value(), "System requested ResMut<T> for an extension service that was not installed");
            return {std::addressof(*found)};
        }
    }
};

template <typename T>
struct ParameterResolver<EventReader<T>> {
    template <typename CarrierType>
        requires(Reflect::BundleProvides<EventBus, typename CarrierType::Services>() ||
                 Reflect::BundleProvides<ExtensionServices, typename CarrierType::Services>())
    static auto Resolve(CarrierType& carrier) noexcept -> EventReader<T> {
        if constexpr (Reflect::BundleProvides<EventBus, typename CarrierType::Services>()) {
            const EventBus* bus = Reflect::FindService<EventBus>(carrier.services);
            ZHLN::Assert(bus != nullptr, "EventBus missing from service bundle");
            return bus->template Reader<T>();
        } else {
            const auto* extensions = Reflect::FindService<ExtensionServices>(carrier.services);
            ZHLN::Assert(extensions != nullptr, "ExtensionServices missing from service bundle");
            auto found = extensions->template Get<EventBus>();
            ZHLN::Assert(found.has_value(), "System requested EventReader<T> without an EventBus in services or ExtensionServices");
            return found->template Reader<T>();
        }
    }
};

template <typename T>
struct ParameterResolver<EventWriter<T>> {
    template <typename CarrierType>
        requires(Reflect::BundleProvides<EventBus, typename CarrierType::Services>() ||
                 Reflect::BundleProvides<ExtensionServices, typename CarrierType::Services>())
    static auto Resolve(CarrierType& carrier) -> EventWriter<T> {
        if constexpr (Reflect::BundleProvides<EventBus, typename CarrierType::Services>()) {
            EventBus* bus = Reflect::FindService<EventBus>(carrier.services);
            ZHLN::Assert(bus != nullptr, "EventBus missing from service bundle");
            return bus->template Writer<T>();
        } else {
            auto* extensions = Reflect::FindService<ExtensionServices>(carrier.services);
            ZHLN::Assert(extensions != nullptr, "ExtensionServices missing from service bundle");
            auto found = extensions->template Get<EventBus>();
            ZHLN::Assert(found.has_value(), "System requested EventWriter<T> without an EventBus in services or ExtensionServices");
            return found->template Writer<T>();
        }
    }
};

// A node's own state. The block was allocated for *this* node from the layout its
// signature produced, so the lookup scans a handful of slots by compile-time
// Reflect::TypeKey<T>() -- no runtime id resolution, no world, and nothing
// outside this system can reach the storage.
//
// The asserts are the mis-registration boundary: a hand-built SystemInfo that
// names a function taking Local<T> without describing the layout, or describing a
// different one, stops here with the reason instead of reading garbage.
template <typename T>
struct ParameterResolver<Local<T>> {
    template <typename CarrierType>
    static auto Resolve(CarrierType& carrier) noexcept -> Local<T> {
        const LocalStateView& state = carrier.local;
        ZHLN::Assert(state.block != nullptr, "Local<T> in a system whose node was given no state: the graph allocates it from the signature");
        constexpr uint64_t targetKey = Reflect::TypeKey<T>();
        for (size_t i = 0; i < state.count; ++i) {
            if (state.slots[i].typeKey == targetKey) {
                return {static_cast<T*>(static_cast<void*>(static_cast<std::byte*>(state.block) + state.slots[i].offset))};
            }
        }
        ZHLN::Assert(false, "This node's state carries no slot of the type this system asked for: the layout and the signature disagree");
        return {};
    }
};

// A service the *graph* may or may not provide, without a null check at run
// time: whether the bundle has it is answered while compiling, and only the
// absence case produces a nullopt.
template <TemplatedDetail::OptionalResourceParam Param>
struct ParameterResolver<Param> {
    using Value = typename Param::value_type;
    using Clean = std::remove_const_t<Value>;

    // Always resolvable: a bundle that carries neither the service nor the
    // extension store answers nullopt, which is what the optional spelling is
    // for. A withheld type is never taken from the store -- it answers nullopt
    // instead, so the capability the bundle withheld cannot be routed around.
    template <typename CarrierType>
        requires (!IsUnscheduledWorldAccess<Clean>)
    static auto Resolve(CarrierType& carrier) noexcept -> Param {
        if constexpr (Reflect::BundleProvides<Clean, typename CarrierType::Services>()) {
            return *Reflect::FindService<Clean>(carrier.services);
        } else if constexpr (Reflect::BundleProvides<ZHLN::Optional<Clean&>, typename CarrierType::Services>()) {
            auto* slot = Reflect::FindService<ZHLN::Optional<Clean&>>(carrier.services);
            return (slot != nullptr && slot->has_value()) ? Param(**slot) : Param(std::nullopt);
        } else if constexpr (!IsWithheld<Clean> && Reflect::BundleProvides<ExtensionServices, typename CarrierType::Services>()) {
            auto* extensions = Reflect::FindService<ExtensionServices>(carrier.services);
            if constexpr (std::is_const_v<Value>) {
                return std::as_const(*extensions).template Get<Clean>();
            } else {
                return extensions->template Get<Clean>();
            }
        } else {
            return std::nullopt;
        }
    }
};

// The per-worker scratch, from this frame's pool.
template <typename T, size_t N>
struct ParameterResolver<SoAScratch<T, N>> {
    template <typename CarrierType>
    static auto Resolve(CarrierType& carrier) -> SoAScratch<T, N> {
        ZHLN::Assert(carrier.frame.scratch != nullptr, "This graph's frames carry no scratch pool");
        auto& arena = carrier.frame.scratch->GetWorkerArena(TaskSystem::GetWorkerIndex());
        return SoAScratch<T, N>(arena.Allocate(SoABlock<T>::ComputeByteSize(N), SoABlock<T>::StreamAlignment));
    }
};

// The arena itself, for a system whose scratch shape is not fixed by its
// signature: it allocates what it needs and the graph still resets it at the
// frame boundary. Prefer SoAScratch<T, N> where N is knowable -- the allocation
// there is sized and aligned by the layout rather than by the caller's estimate.
template <>
struct ParameterResolver<LinearArena&> {
    template <typename CarrierType>
    static auto Resolve(CarrierType& carrier) -> LinearArena& {
        ZHLN::Assert(carrier.frame.scratch != nullptr, "This graph's frames carry no scratch pool");
        return carrier.frame.scratch->GetWorkerArena(TaskSystem::GetWorkerIndex());
    }
};

namespace TemplatedDetail {

template <typename Inspector, std::size_t I>
inline constexpr bool IsLocalParameter = IsLocalParam<std::remove_cvref_t<typename Inspector::template ParameterType<I>>>;

template <typename Inspector, std::size_t I>
using LocalParameterType = typename std::remove_cvref_t<typename Inspector::template ParameterType<I>>::Target;

// How many Local<T> the signature names. The slot table is sized by this.
template <auto SystemFn>
consteval auto LocalSlotCount() -> std::size_t {
    using Inspector       = Reflect::CallableInspector<SystemFn>;
    std::size_t slotCount = 0;
    [&]<std::size_t... Is>(std::index_sequence<Is...>) {
        ((IsLocalParameter<Inspector, Is> ? ++slotCount : slotCount), ...);
    }(std::make_index_sequence<Inspector::ParameterCount()> {});
    return slotCount;
}

// The signature's state, laid out at compile time: aligned offsets in
// declaration order, compile-time TypeKey<T>(), total size/alignment, and the
// per-slot construct/destroy pair stored in static constexpr storage.
template <auto SystemFn>
struct LocalLayoutStorage {
    static constexpr std::size_t kSlotCount = LocalSlotCount<SystemFn>();

    struct Described {
        std::array<LocalSlotDesc, kSlotCount> slots {};
        std::size_t                           size  = 0;
        std::size_t                           align = 1;
    };

    static consteval auto Compute() -> Described {
        using Inspector = Reflect::CallableInspector<SystemFn>;
        Described   desc {};
        std::size_t index  = 0;
        std::size_t offset = 0;

        [&]<std::size_t... Is>(std::index_sequence<Is...>) {
            (
                [&] {
                    if constexpr (IsLocalParameter<Inspector, Is>) {
                        using T             = LocalParameterType<Inspector, Is>;
                        offset              = Math::AlignUp(offset, alignof(T));
                        desc.slots[index++] = LocalSlotDesc {
                            .typeKey   = Reflect::TypeKey<T>(),
                            .offset    = static_cast<uint32_t>(offset),
                            .construct = +[](void* slot) { ::new (slot) T {}; },
                            .destroy   = +[](void* slot) { std::destroy_at(static_cast<T*>(slot)); },
                        };
                        offset += sizeof(T);
                        desc.align = alignof(T) > desc.align ? alignof(T) : desc.align;
                    }
                }(),
                ...);
        }(std::make_index_sequence<Inspector::ParameterCount()> {});
        desc.size = offset;
        return desc;
    }

    static constexpr Described kDescribed = Compute();
};

template <auto SystemFn>
[[nodiscard]] consteval auto MakeLocalLayout() noexcept -> LocalLayout {
    using Storage = LocalLayoutStorage<SystemFn>;
    return LocalLayout {
        .slots = Storage::kDescribed.slots,
        .size  = Storage::kDescribed.size,
        .align = Storage::kDescribed.align,
    };
}

// ------ signature checks over the written parameter types -------------------
// Two Local<T> of one type would resolve to one slot, and a Local<T> beside a
// Res<T> names one state on both sides of the boundary. Both are mistakes in the
// signature, and both are rejected where the system is added.

template <typename Clean>
struct ServiceTargetOf {
    static constexpr bool defined = false;
};

template <typename T>
struct ServiceTargetOf<Res<T>> {
    static constexpr bool defined = true;
    using Type                    = T;
};

template <typename T>
struct ServiceTargetOf<ResMut<T>> {
    static constexpr bool defined = true;
    using Type                    = T;
};

// ZHLN::Optional is an alias template whose expansion puts T in a non-deduced
// context, so a partial specialization on ZHLN::Optional<T&> is never matched.
// Use a concept-constrained specialization (see OptionalResourceParam) instead.
template <OptionalResourceParam Param>
struct ServiceTargetOf<Param> {
    static constexpr bool defined = true;
    using Type                    = typename Param::value_type;
};

template <typename Inspector, std::size_t I, std::size_t J>
consteval auto LocalPairDuplicates() -> bool {
    if constexpr (IsLocalParameter<Inspector, I> && IsLocalParameter<Inspector, J>) {
        return std::is_same_v<LocalParameterType<Inspector, I>, LocalParameterType<Inspector, J>>;
    } else {
        return false;
    }
}

template <typename Inspector, std::size_t I, std::size_t J>
consteval auto LocalPairNamesService() -> bool {
    using LocalParam = std::remove_cvref_t<typename Inspector::template ParameterType<I>>;
    using OtherParam = std::remove_cvref_t<typename Inspector::template ParameterType<J>>;

    if constexpr (IsLocalParam<LocalParam> && ServiceTargetOf<OtherParam>::defined) {
        return std::is_same_v<typename LocalParam::Target, typename ServiceTargetOf<OtherParam>::Type>;
    } else {
        return false;
    }
}

template <auto SystemFn, std::size_t I>
consteval auto LocalRowIsUnique() -> bool {
    using Inspector = Reflect::CallableInspector<SystemFn>;
    bool unique     = true;
    [&]<std::size_t... Js>(std::index_sequence<Js...>) {
        ((unique = unique && !(Js > I && LocalPairDuplicates<Inspector, I, Js>())), ...);
    }(std::make_index_sequence<Inspector::ParameterCount()> {});
    return unique;
}

template <auto SystemFn>
consteval auto LocalParametersAreUnique() -> bool {
    using Inspector = Reflect::CallableInspector<SystemFn>;
    bool unique     = true;
    [&]<std::size_t... Is>(std::index_sequence<Is...>) {
        ((unique = unique && LocalRowIsUnique<SystemFn, Is>()), ...);
    }(std::make_index_sequence<Inspector::ParameterCount()> {});
    return unique;
}

template <auto SystemFn, std::size_t I>
consteval auto LocalRowShadowsNoService() -> bool {
    using Inspector = Reflect::CallableInspector<SystemFn>;
    bool clean      = true;
    [&]<std::size_t... Js>(std::index_sequence<Js...>) {
        ((clean = clean && !LocalPairNamesService<Inspector, I, Js>()), ...);
    }(std::make_index_sequence<Inspector::ParameterCount()> {});
    return clean;
}

template <auto SystemFn>
consteval auto LocalParametersShadowNoService() -> bool {
    using Inspector = Reflect::CallableInspector<SystemFn>;
    bool clean      = true;
    [&]<std::size_t... Is>(std::index_sequence<Is...>) {
        ((clean = clean && LocalRowShadowsNoService<SystemFn, Is>()), ...);
    }(std::make_index_sequence<Inspector::ParameterCount()> {});
    return clean;
}

template <typename Inspector, std::size_t I, std::size_t J>
consteval auto EventPairConflictsInSameSignature() -> bool {
    using ParamI = std::remove_cvref_t<typename Inspector::template ParameterType<I>>;
    using ParamJ = std::remove_cvref_t<typename Inspector::template ParameterType<J>>;
    if constexpr (EventParamTraits<ParamI>::value && EventParamTraits<ParamJ>::value) {
        if constexpr (std::is_same_v<typename EventParamTraits<ParamI>::Event, typename EventParamTraits<ParamJ>::Event>) {
            return EventParamTraits<ParamI>::mode == Access::Write || EventParamTraits<ParamJ>::mode == Access::Write;
        }
    }
    return false;
}

template <auto SystemFn, std::size_t I>
consteval auto EventRowIsDisjoint() -> bool {
    using Inspector = Reflect::CallableInspector<SystemFn>;
    bool clean      = true;
    [&]<std::size_t... Js>(std::index_sequence<Js...>) {
        ((clean = clean && !(Js > I && EventPairConflictsInSameSignature<Inspector, I, Js>())), ...);
    }(std::make_index_sequence<Inspector::ParameterCount()> {});
    return clean;
}

template <auto SystemFn>
consteval auto EventParametersAreDisjoint() -> bool {
    using Inspector = Reflect::CallableInspector<SystemFn>;
    bool clean      = true;
    [&]<std::size_t... Is>(std::index_sequence<Is...>) {
        ((clean = clean && EventRowIsDisjoint<SystemFn, Is>()), ...);
    }(std::make_index_sequence<Inspector::ParameterCount()> {});
    return clean;
}

template <auto SystemFn>
consteval auto SignatureUsesCommandBuffer() -> bool {
    using Inspector = Reflect::CallableInspector<SystemFn>;
    bool uses       = false;
    [&]<std::size_t... Is>(std::index_sequence<Is...>) {
        ((uses = uses || std::is_same_v<typename Inspector::template ParameterType<Is>, EntityCommandBuffer&>), ...);
    }(std::make_index_sequence<Inspector::ParameterCount()> {});
    return uses;
}

// Direct phase calls do not have a graph node, so they cannot resolve node
// state or a raw registry. They may use queries, ordinary service views,
// frame values and, for the playback form only, a private command buffer;
// the phase owner provides isolation.
template <typename Param>
inline constexpr bool SequentialParameter =
    std::is_same_v<Param, EntityCommandBuffer&> ||
    (std::is_same_v<Param, std::remove_cvref_t<Param>> &&
     (IsQuery<Param> || IsExclusiveQuery<Param> || ResourceView<Param>::value || OptionalResourceParam<Param> ||
      std::is_same_v<Param, FrameDt> || std::is_same_v<Param, FrameAlpha> || std::is_same_v<Param, FrameIndex>));

template <auto SystemFn>
consteval auto SequentialParameters() -> bool {
    using Inspector = Reflect::CallableInspector<SystemFn>;
    return []<std::size_t... Is>(std::index_sequence<Is...>) {
        return (SequentialParameter<typename Inspector::template ParameterType<Is>> && ...);
    }(std::make_index_sequence<Inspector::ParameterCount()> {});
}

} // namespace TemplatedDetail

// A system parameter is admissible when the graph's carrier can resolve it. The
// gate AddSystem<SystemFn>() applies is this predicate, so "which parameters may
// this graph provide" has exactly one answer, in the resolver table rather than
// in a hand-maintained list beside it.
template <typename CarrierT, typename Param>
concept ResolvableFrom = !IsUnscheduledWorldAccess<Param> &&
    requires(CarrierT& carrier) {
    // The parameter is resolved as written. A reference parameter is part of the
    // signature's meaning (Res<T> is the indirection),
    // so stripping the reference here would silently change what a system asked
    // for -- and would miss the specialization that answers it.
    ParameterResolver<Param>::Resolve(carrier);
};

// The gate itself. The walk has to be a *constant expression* -- that is what
// lets the rejection happen at the AddSystem call -- so it goes through the
// inspector's parameter *aliases* rather than instantiating a callback over
// them (ForEachParameter deliberately runs after the types are known, which is
// not a constant expression).
template <typename CarrierT, auto Fn, std::size_t... Is>
consteval auto EveryParameterResolvable(std::index_sequence<Is...> /*unused*/) -> bool {
    return (ResolvableFrom<CarrierT, typename Reflect::CallableInspector<Fn>::template ParameterType<Is>> && ...);
}

// A system whose signature this graph cannot satisfy is rejected here, as an
// immediate call at the AddSystem site: the diagnostic carries the system's
// identity through the instantiation trace, and there is no runtime
// equivalent -- by the time Execute runs, every parameter is known to exist.
template <auto SystemFn, typename CarrierT>
consteval void AdmitParameters() {
    static_assert(
        TemplatedDetail::LocalParametersAreUnique<SystemFn>(),
        "This system names two Local<T> parameters of the same type: both would resolve to the one slot the signature allocated. "
        "Give them distinct types -- a small struct wrapping the state is enough."
    );
    static_assert(
        TemplatedDetail::LocalParametersShadowNoService<SystemFn>(),
        "This system names the same T as both Local<T> and a service (Res<T>/ResMut<T>/Optional<T&>): one state cannot be node-private "
        "and shared at the same time. Keep the Local<T> for scratch the system owns, or the service for state the domain shares."
    );
    static_assert(
        TemplatedDetail::EventParametersAreDisjoint<SystemFn>(),
        "This system names conflicting EventWriter<T> / EventReader<T> parameters for the same event type T in one signature. "
        "Split producer and consumer into separate systems or take a single EventWriter<T>."
    );
    static_assert(
        EveryParameterResolvable<CarrierT, SystemFn>(std::make_index_sequence<Reflect::CallableInspector<SystemFn>::ParameterCount()> {}),
        "A system parameter cannot be resolved by this graph. Either add the service it asks for to the graph's service bundle, "
        "or ask for something every graph resolves: Query<...>, ExclusiveQuery<...>, EntityCommandBuffer&, FrameDt/FrameAlpha/FrameIndex, Local<T> "
        "for the node's own state, EventReader<T>/EventWriter<T> (with EventBus in services), Res<T>/ResMut<T>/Optional<T&> for a service "
        "the bundle provides, SoAScratch<T, N> or LinearArena&."
    );
}

using SystemFunc = void (*)(void*);
using SystemResetFunc = void (*)(void*) noexcept;

struct SystemInfo {
    SystemFunc                      update_func = nullptr;
    const char*                     name        = "UnnamedSystem";
    std::span<const ResourceAccess> access_pattern {};
    std::span<const uint64_t>       query_keys {};

    // The state this system's signature keeps between frames, described by the
    // signature itself: one slot per Local<T>, pointing at static constexpr
    // metadata with offsets and construct/destroy hooks. Empty when the system
    // names no Local<T>. A hand-built SystemInfo may leave it empty; a function
    // that resolves a Local<T> without one stops at the resolver.
    LocalLayout local {};

    void* userData          = nullptr;
    bool  usesCommandBuffer = false;
    bool  enabled           = true;
};

enum class DynamicPlacement : uint8_t {
    Append = 0,
    Before = 1,
    After  = 2,
};

enum class DynamicAddStatus : uint8_t {
    Ok = 0,
    Busy,
    DuplicateName,
    AnchorNotFound,
    InvalidArgument,
};

struct DynamicSystemSpec {
    uint64_t                    token             = 0;
    std::string                 name {};
    DynamicPlacement            placement         = DynamicPlacement::Append;
    std::string                 anchor {};
    SystemFunc                  updateFunc        = nullptr;
    void*                       userData          = nullptr;
    SystemResetFunc             reset             = nullptr;
    std::vector<ResourceAccess> accesses {};
    std::vector<uint64_t>       queryKeys {};
    bool                        usesCommandBuffer = false;
    bool                        enabled           = true;
};

// The state one node owns: the bytes its signature asked for, plus the operations
// that construct and destroy what lives in them. Owning this in the node means
// clearing a graph, destroying it, or moving it does the right thing without a
// hand-written loop at each site.
class LocalBlock {
  public:
    LocalBlock() noexcept = default;
    ~LocalBlock() noexcept {
        Reset();
    }

    LocalBlock(const LocalBlock&)                    = delete;
    auto operator=(const LocalBlock&) -> LocalBlock& = delete;

    LocalBlock(LocalBlock&& other) noexcept {
        Take(other);
    }
    auto operator=(LocalBlock&& other) noexcept -> LocalBlock& {
        if (this != &other) {
            Reset();
            Take(other);
        }
        return *this;
    }

    // Allocate the layout and bring every slot to life, in declaration order.
    void Adopt(LocalLayout layout) {
        Reset();
        _layout = layout;
        if (_layout.size == 0) {
            return;
        }
        _block = ::operator new(_layout.size, std::align_val_t(_layout.align));
        for (const LocalSlotDesc& slot: _layout.slots) {
            slot.construct(static_cast<std::byte*>(_block) + slot.offset);
        }
    }

    // Destroy and default-reconstruct every slot in place, keeping the block
    // and layout intact across a scene reset without rebuilding the graph.
    void Reinitialize() {
        if (_block == nullptr) {
            return;
        }
        for (const auto& slot: std::ranges::reverse_view(_layout.slots)) {
            slot.destroy(static_cast<std::byte*>(_block) + slot.offset);
        }
        for (const LocalSlotDesc& slot: _layout.slots) {
            slot.construct(static_cast<std::byte*>(_block) + slot.offset);
        }
    }

    // Take the state down, in reverse order, and hand the bytes back.
    void Reset() noexcept {
        if (_block != nullptr) {
            for (const auto& slot: std::ranges::reverse_view(_layout.slots)) {
                slot.destroy(static_cast<std::byte*>(_block) + slot.offset);
            }
            ::operator delete(_block, std::align_val_t(_layout.align));
            _block = nullptr;
        }
        _layout = {};
    }

    [[nodiscard]] auto Pointer() const noexcept -> void* {
        return _block;
    }
    [[nodiscard]] auto Slots() const noexcept -> const LocalSlotDesc* {
        return _layout.slots.data();
    }
    [[nodiscard]] auto SlotCount() const noexcept -> size_t {
        return _layout.slots.size();
    }

  private:
    void Take(LocalBlock& other) noexcept {
        _block  = std::exchange(other._block, nullptr);
        _layout = std::move(other._layout);
    }

    void*       _block = nullptr;
    LocalLayout _layout {};
};

// Optional scheduling dependency for an ECS graph. Task argument storage and
// the completion counter belong to Execute(), so a scheduler must finish every
// submitted task before Wait returns. Graph tasks update the counter themselves;
// Dispatch must not alter it. Calls may be re-entrant or arrive from workers.
// The scheduler is caller-owned and must outlive any graph execution using it.
class GraphTaskScheduler {
  public:
    virtual ~GraphTaskScheduler() = default;
    virtual void Dispatch(std::span<const TaskSystem::Task> tasks) = 0;
    virtual void Wait(TaskSystem::Counter& completion) = 0;
};

// The mechanism of a graph: nodes, conflict analysis, parallel dispatch. It
// knows nothing about services or frames -- what a system is invoked with is
// whatever carrier the derived, typed graph hands it, erased to void* here.
class SystemGraphCore {
  public:
    SystemGraphCore()  = default;
    ~SystemGraphCore() = default;

    SystemGraphCore(const SystemGraphCore&)                        = delete;
    auto operator=(const SystemGraphCore&) -> SystemGraphCore&     = delete;
    SystemGraphCore(SystemGraphCore&&) noexcept                    = default;
    auto operator=(SystemGraphCore&&) noexcept -> SystemGraphCore& = default;

    // The legacy API remains for extension authors who cannot yet express
    // their component accesses in their signature. The function pointer takes
    // the carrier the graph was executed with.
    void AddSystem(SystemInfo info);
    void AddSystem(SystemInfo info, std::vector<ResourceAccess> ownedAccesses);
    auto AddSystemBefore(SystemInfo info, std::string_view beforeSystem) -> bool;
    auto AddSystemBefore(SystemInfo info, std::vector<ResourceAccess> ownedAccesses, std::string_view beforeSystem) -> bool;

    // Runtime dynamic system management (used by the COM ISystemScheduler seam).
    // Preserves core nodes and their Local<T> state in place across add/remove.
    [[nodiscard]] auto AddDynamicSystem(DynamicSystemSpec spec) -> DynamicAddStatus;
    auto               RemoveDynamicSystem(uint64_t token) -> bool;
    auto               SetDynamicSystemEnabled(uint64_t token, bool enabled) noexcept -> bool;
    void               ClearDynamicSystems() noexcept;
    [[nodiscard]] auto HasSystem(std::string_view name) const noexcept -> bool;
    [[nodiscard]] auto IsExecuting() const noexcept -> bool;

    void DeclareExternalWrites(const char* label, std::span<const ResourceAccess> accesses);
    void DeclareExternalWrites(const char* label, std::initializer_list<ResourceAccess> accesses);

    void Compile();
    void Execute(void* carrier);

    // Inherited by SimGraph and the Engine::GetRenderGraph() RenderGraph.
    // Set only while Execute is idle; nullptr restores TaskSystem dispatch.
    void SetTaskScheduler(GraphTaskScheduler* scheduler) noexcept { _taskScheduler = scheduler; }

    void               SetSystemEnabled(std::string_view name, bool enabled) noexcept;
    [[nodiscard]] auto IsSystemEnabled(std::string_view name) const noexcept -> bool;
    [[nodiscard]] auto GetSystemCount() const noexcept -> size_t;
    [[nodiscard]] auto IsEmpty() const noexcept -> bool;
    void               ResetLocals();
    void               Clear() noexcept;

    [[nodiscard]] static auto HasConflict(const SystemInfo& systemA, const SystemInfo& systemB) noexcept -> bool;
    [[nodiscard]] static auto HasConflict(std::span<const ResourceAccess> accessesA, std::span<const ResourceAccess> accessesB) noexcept -> bool;

  protected:
    void BindCommandRegistry(Registry& registry, EntityCommandBuffer::DestroyFn destroy = nullptr) noexcept;
    [[nodiscard]] auto CommandDestroy() const noexcept -> EntityCommandBuffer::DestroyFn { return _commandDestroy; }

  private:
    struct Node {
        SystemInfo                           info {};
        // Populated only for DeclareExternalWrites and dynamic nodes;
        // constexpr SystemSignature nodes leave these empty.
        uint64_t                             dynamicToken = 0;
        SystemResetFunc                     reset = nullptr;
        std::string                          ownedName {};
        DynamicPlacement                     anchorPlacement = DynamicPlacement::Append;
        std::string                          anchorName {};
        std::vector<ResourceAccess>          ownedAccesses {};
        std::vector<uint64_t>                ownedQueryKeys {};
        std::vector<uint32_t>                dependents {};
        uint32_t                             initialDependencyCount = 0;

        // This node's own state (Local<T>), allocated from the layout in `info`
        // when the node is added and destroyed with the node.
        LocalBlock                           local {};
        std::unique_ptr<EntityCommandBuffer> ecb {};
        std::vector<SparseSet*>              cachedQuerySets {};
        uint64_t                             cachedSchemaEpoch = ~uint64_t {0};

        [[nodiscard]] auto EffectiveAccessPattern() const noexcept -> std::span<const ResourceAccess> {
            return !ownedAccesses.empty() ? std::span<const ResourceAccess>(ownedAccesses) : info.access_pattern;
        }
    };

    struct ExecFlag {
        std::atomic<bool> active {false};
        ExecFlag() = default;
        ExecFlag(ExecFlag&& other) noexcept : active(other.active.exchange(false, std::memory_order::acq_rel)) {}
        auto operator=(ExecFlag&& other) noexcept -> ExecFlag& {
            active.store(other.active.exchange(false, std::memory_order::acq_rel), std::memory_order::release);
            return *this;
        }
    };

    struct ExecutionContext;
    struct NodePayload;

    static void TaskThunk(void* arg);
    void        DispatchNode(ExecutionContext& ctx, uint32_t nodeIdx);
    void        DispatchTasks(std::span<const TaskSystem::Task> tasks);
    void        WaitForTasks(TaskSystem::Counter& completion);
    void        RefreshOwnedPointers() noexcept;

    // Allocate this node's Local<T> storage and optional private command buffer
    // from the layout its signature produced. Every path that adds a node goes
    // through here.
    void AdoptLocal(Node& node);

    Registry*                      _commandRegistry = nullptr;
    EntityCommandBuffer::DestroyFn _commandDestroy  = nullptr;
    GraphTaskScheduler*            _taskScheduler   = nullptr;
    std::vector<Node>              _nodes;
    std::vector<uint32_t>          _entryNodes;
    ExecFlag                       _executing {};
};

// A graph that provides `Services`. The services are the graph's, not the
// frame's: they are bound once, they are references (nothing to null-check), and
// a system that asks for something they do not provide does not compile.
template <typename Services>
class SystemGraph: public SystemGraphCore {
  public:
    using CarrierType = Carrier<Services>;

    // A bundle with no members needs no engine services: such a graph (the tests'
    // NoServices graphs, for instance) is built from the registry alone.
    explicit SystemGraph(ECS::Registry& registry, EntityCommandBuffer::DestroyFn destroy = nullptr) noexcept
        requires(std::is_empty_v<Services>)
        : _registry(registry), _services(EmptyServices()) {
        BindCommandRegistry(_registry, destroy);
    }

    SystemGraph(ECS::Registry& registry, Services& services, EntityCommandBuffer::DestroyFn destroy = nullptr) noexcept
        : _registry(registry), _services(services) {
        BindCommandRegistry(_registry, destroy);
        static_assert(
            Reflect::TemplatedDetail::BundleTypesAreUnique<Services>(),
            "Two members of this graph's service bundle have the same type, so by-type resolution would silently pick one of "
            "them: give the services distinct types."
        );
    }

    SystemGraph(const SystemGraph&)                        = delete;
    auto operator=(const SystemGraph&) -> SystemGraph&     = delete;
    SystemGraph(SystemGraph&&) noexcept                    = default;
    auto operator=(SystemGraph&&) noexcept -> SystemGraph& = default;

    // The admission gate: a system whose signature this graph cannot satisfy is
    // rejected here, at the call site, with one message. There is no runtime
    // equivalent -- by the time Execute runs, every parameter is known to exist.
    // The mechanism's own entry points stay reachable: a caller that hand-builds a
    // SystemInfo (tests, tooling) registers it exactly as before.
    using SystemGraphCore::AddSystem;
    using SystemGraphCore::AddSystemBefore;

    template <auto SystemFn>
    void AddSystem() {
        AdmitParameters<SystemFn, CarrierType>();
        SystemGraphCore::AddSystem(MakeSystemInfo<SystemFn>());
    }

    template <auto SystemFn>
    auto AddSystemBefore(std::string_view beforeSystem) -> bool {
        AdmitParameters<SystemFn, CarrierType>();
        return SystemGraphCore::AddSystemBefore(MakeSystemInfo<SystemFn>(), beforeSystem);
    }

    void Execute(const ZHLN::Frame& frame) {
        CarrierType carrier {.registry = _registry, .services = _services, .frame = frame};
        SystemGraphCore::Execute(&carrier);
    }

    // Invoke a stateless system at an externally ordered phase boundary, not
    // as a graph node. The caller must ensure no graph or other world work is
    // running concurrently: this call does not participate in hazard ordering.
    // It resolves against the graph's already-bound world and services without
    // giving the system a Registry&. Node-local state and ECBs are deliberately
    // unavailable here; such work belongs in a graph or an explicit barrier.
    template <auto SystemFn>
        requires (TemplatedDetail::SequentialParameters<SystemFn>() && !TemplatedDetail::SignatureUsesCommandBuffer<SystemFn>())
    void InvokeSequential(const ZHLN::Frame& frame) {
        AdmitParameters<SystemFn, CarrierType>();
        CarrierType carrier {.registry = _registry, .services = _services, .frame = frame};
        SystemSignature<SystemFn>::template Invoke<ParameterResolver, CarrierType>(carrier);
    }

    // Invoke at an externally ordered barrier, recording into the caller's
    // existing buffer without playing it back. The buffer must target this
    // graph's world; the phase owner owns isolation, ordering, and playback.
    template <auto SystemFn>
        requires (TemplatedDetail::SequentialParameters<SystemFn>() && TemplatedDetail::SignatureUsesCommandBuffer<SystemFn>())
    void InvokeSequentialWithCommands(const ZHLN::Frame& frame, EntityCommandBuffer& commands) {
        AdmitParameters<SystemFn, CarrierType>();
        ZHLN::PanicIf(!commands.Targets(_registry), "A sequential phase command buffer must target the graph's registry");
        CarrierType carrier {.registry = _registry, .services = _services, .frame = frame, .ecb = &commands};
        SystemSignature<SystemFn>::template Invoke<ParameterResolver, CarrierType>(carrier);
    }

    // As above, but structural commands use a private buffer and are played
    // back before returning. In particular this never flushes the engine's main
    // buffer. The caller still owns the phase's concurrency and ordering.
    template <auto SystemFn>
        requires (TemplatedDetail::SequentialParameters<SystemFn>() && TemplatedDetail::SignatureUsesCommandBuffer<SystemFn>())
    void InvokeSequentialAndPlayback(const ZHLN::Frame& frame) {
        AdmitParameters<SystemFn, CarrierType>();
        EntityCommandBuffer commands {_registry, CommandDestroy()};
        CarrierType carrier {.registry = _registry, .services = _services, .frame = frame, .ecb = &commands};
        SystemSignature<SystemFn>::template Invoke<ParameterResolver, CarrierType>(carrier);
        commands.Playback();
    }

  private:
    static auto EmptyServices() noexcept -> Services& {
        static Services instance {};
        return instance;
    }

    template <auto SystemFn>
    static auto MakeSystemInfo() -> SystemInfo {
        using Signature = SystemSignature<SystemFn>;
        SystemInfo info;
        info.name              = Signature::NameCString();
        info.update_func       = &CarrierThunk<SystemFn>;
        info.access_pattern    = Signature::AccessPattern();
        info.query_keys        = Signature::QueryKeys();
        // The signature's own description of the state it keeps between frames;
        // the node allocates the block from it. A system with no Local<T> gets an
        // empty layout and no allocation.
        info.local             = TemplatedDetail::MakeLocalLayout<SystemFn>();
        info.usesCommandBuffer = TemplatedDetail::SignatureUsesCommandBuffer<SystemFn>();
        return info;
    }

    // The erased boundary: the core calls this with the carrier it was executed
    // with and the storage it allocated for this node, and the concrete carrier
    // type comes back at the first instruction.
    //
    // The carrier is copied rather than mutated: it is shared by every node, some
    // of which run at the same time, so the node's state is attached to a local
    // copy for the duration of this one invocation.
    template <auto SystemFn>
    static void CarrierThunk(void* arg) {
        const auto* call    = static_cast<const SystemCall*>(arg);
        CarrierType carrier = *static_cast<const CarrierType*>(call->carrier);
        carrier.local       = LocalStateView {.block = call->local, .slots = call->slots, .count = call->slotCount};
        carrier.ecb         = call->ecb;
        carrier.querySets   = call->querySets;
        SystemSignature<SystemFn>::template Invoke<ParameterResolver, CarrierType>(carrier);
    }

    ECS::Registry& _registry;
    Services&      _services;
};

} // namespace ZHLN::ECS
