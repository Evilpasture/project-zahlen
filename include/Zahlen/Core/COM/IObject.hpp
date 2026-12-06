// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/Core/COM/IObject.hpp
//
// The protocol. Three virtuals are the only things that cross the shared
// library boundary; everything above them is a template on the caller's side
// and is compiled into the caller, never into the callee.
//
// An interface is a pure abstract class deriving *non-virtually* from IObject,
// with no virtual destructor, noexcept methods, and fixed-layout return types.
// COM::Reflect.hpp audits that contract at compile time.

#include <Zahlen/Core/Hash.hpp>
#include <Zahlen/Core/Reflection/CanonicalName.hpp>
#include <Zahlen/Core/Reflection/Class.hpp>
#include <Zahlen/Core/Reflection/LayoutHash.hpp>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <tuple>
#include <type_traits>

namespace ZHLN::COM {

// Extension point for wire-view types (e.g. Span<T>) whose fixed layout stores
// a raw pointer to contiguous elements of type T. Returning a non-void pointee
// causes ComputeWireContractHash to fold the element's recursive wire contract
// hash so changing a field inside T invalidates interface signature hashes.
template <typename T>
struct WirePointeeTrait {
    using type = void;
};

// Hash inline values recursively. Pointer fields have a wire representation
// and a declared type, but do not recursively own the pointed-to object.
template <typename T>
[[nodiscard]] consteval auto WireContractHash() -> uint64_t;

template <typename Iface>
[[nodiscard]] consteval auto InterfaceSignatureHash() -> uint64_t;

namespace TemplatedDetail {

template <typename T>
[[nodiscard]] consteval auto ComputeWireContractHash() -> uint64_t {
    using Bare       = std::remove_cvref_t<T>;
    std::size_t hash = Hash64(Reflect::CanonicalTypeName<T>());
    HashCombine(hash, static_cast<std::size_t>(std::is_const_v<std::remove_reference_t<T>>),
                      static_cast<std::size_t>(std::is_volatile_v<std::remove_reference_t<T>>),
                      static_cast<std::size_t>(std::is_lvalue_reference_v<T>),
                      static_cast<std::size_t>(std::is_rvalue_reference_v<T>));
    if constexpr (!std::is_void_v<Bare>) {
        HashCombine(hash, Reflect::LayoutHash<Bare>());
        using Pointee = typename WirePointeeTrait<Bare>::type;
        if constexpr (!std::is_void_v<Pointee>) {
            HashCombine(hash, WireContractHash<Pointee>());
        }
        if constexpr (std::is_enum_v<Bare>) {
            HashCombine(hash, WireContractHash<std::underlying_type_t<Bare>>());
        } else if constexpr (std::is_bounded_array_v<Bare>) {
            HashCombine(hash, WireContractHash<std::remove_extent_t<Bare>>());
        } else if constexpr (std::is_class_v<Bare> && std::is_standard_layout_v<Bare>) {
            Reflect::ForEachBase<Bare>([&]<typename Base>() consteval { HashCombine(hash, WireContractHash<Base>()); });
            Reflect::ForEachDeclaredFieldType<Bare>([&]<typename Field>(std::string_view name) consteval {
                HashCombine(hash, Hash64(name), WireContractHash<Field>());
            });
        }
    }
    return hash;
}

template <typename T>
inline constexpr uint64_t kWireContractHash = ComputeWireContractHash<T>();

template <typename Iface>
[[nodiscard]] consteval auto ComputeInterfaceSignatureHash() -> uint64_t {
    static_assert(!Reflect::HasVirtualBases<Iface>());
    std::size_t hash = Hash64(Reflect::CanonicalTypeName<Iface>());
    HashCombine(hash, sizeof(Iface), alignof(Iface));
    std::size_t bases = 0;
    Reflect::ForEachBase<Iface>([&]<typename Base>() consteval {
        ++bases;
        HashCombine(hash, InterfaceSignatureHash<Base>());
    });
    HashCombine(hash, bases);
    std::size_t methods = 0;
    Reflect::ForEachNamedVirtualMethodSignature<Iface>(
        [&]<typename Signature, typename DeclaredType>(std::string_view name) consteval {
            ++methods;
            HashCombine(hash, Hash64(name), Signature::IsNoexcept,
                        WireContractHash<typename Signature::ReturnType>());
            [&]<typename... Args>(std::type_identity<std::tuple<Args...>>) consteval {
                using Return              = typename Signature::ReturnType;
                constexpr bool     nt     = Signature::IsNoexcept;
                constexpr unsigned quals  =
                    std::is_same_v<DeclaredType, Return(Args...) noexcept(nt)> * 1u +
                    std::is_same_v<DeclaredType, Return(Args...) const noexcept(nt)> * 2u +
                    std::is_same_v<DeclaredType, Return(Args...) volatile noexcept(nt)> * 3u +
                    std::is_same_v<DeclaredType, Return(Args...) const volatile noexcept(nt)> * 4u +
                    std::is_same_v<DeclaredType, Return(Args...) & noexcept(nt)> * 5u +
                    std::is_same_v<DeclaredType, Return(Args...) const & noexcept(nt)> * 6u +
                    std::is_same_v<DeclaredType, Return(Args...) volatile & noexcept(nt)> * 7u +
                    std::is_same_v<DeclaredType, Return(Args...) const volatile & noexcept(nt)> * 8u +
                    std::is_same_v<DeclaredType, Return(Args...) && noexcept(nt)> * 9u +
                    std::is_same_v<DeclaredType, Return(Args...) const && noexcept(nt)> * 10u +
                    std::is_same_v<DeclaredType, Return(Args...) volatile && noexcept(nt)> * 11u +
                    std::is_same_v<DeclaredType, Return(Args...) const volatile && noexcept(nt)> * 12u;
                static_assert(quals != 0, "Unsupported virtual method type in COM contract.");
                HashCombine(hash, quals, sizeof...(Args));
                (HashCombine(hash, WireContractHash<Args>()), ...);
            }(std::type_identity<typename Signature::ParameterTypes> {});
        });
    HashCombine(hash, methods);
    return hash;
}

template <typename Iface>
inline constexpr uint64_t kInterfaceSignatureHash = ComputeInterfaceSignatureHash<Iface>();

} // namespace TemplatedDetail

template <typename T>
[[nodiscard]] consteval auto WireContractHash() -> uint64_t {
    return TemplatedDetail::kWireContractHash<T>;
}

// Hash the declared base graph and virtual method signatures (including
// recursive leaf layout hashes of inline return values such as Result<T> and
// Option<T>). Pointers in virtual signatures remain nominal so cyclic
// forward-declared capability interfaces stay order-independent.
template <typename Iface>
[[nodiscard]] consteval auto InterfaceSignatureHash() -> uint64_t {
    return TemplatedDetail::kInterfaceSignatureHash<Iface>;
}

struct InterfaceID {
    uint64_t high = 0;
    uint64_t low  = 0;

    constexpr bool operator==(const InterfaceID&) const noexcept = default;
};

static_assert(std::is_standard_layout_v<InterfaceID> && std::is_trivially_copyable_v<InterfaceID>);

// Compile-time 128-bit identity of an interface: `high` hashes the canonical
// reflected type name, and `low` hashes the full recursive virtual signature
// and inline wire-type contract so QueryInterface rejects return-value/parameter
// layout drift across DSOs before any virtual call can corrupt sret.
template <typename Iface>
[[nodiscard]] consteval InterfaceID InterfaceIdOf() noexcept {
    constexpr std::string_view name = Reflect::CanonicalTypeName<Iface>();
    return InterfaceID {
        .high = Hash64(name),
        .low  = InterfaceSignatureHash<Iface>(),
    };
}

struct IObject {
    virtual uint32_t AddRef() noexcept = 0;
    virtual uint32_t Release() noexcept = 0;

    // The single virtual seam that crosses the shared library boundary. A
    // successful query has already added one reference.
    virtual void* QueryInterface(InterfaceID id) noexcept = 0;

    template <typename TargetInterface>
    [[nodiscard]] TargetInterface* Query() noexcept {
        return static_cast<TargetInterface*>(QueryInterface(InterfaceIdOf<TargetInterface>()));
    }

protected:
    // Deletion goes through Release(), never through an interface pointer.
    ~IObject() = default;
};

} // namespace ZHLN::COM
