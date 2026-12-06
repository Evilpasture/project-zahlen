// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Common.h>
#include <Zahlen/Core/COM/ItaniumMangle.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Core/Hash.hpp>
#include <Zahlen/Core/Reflection/CanonicalName.hpp>
#include <Zahlen/Core/Reflection/Class.hpp>
#include <Zahlen/Core/Reflection/LayoutHash.hpp>
#include <cstddef>
#include <cstdint>
#include <tuple>
#include <type_traits>

namespace ZHLN::COM {

namespace TemplatedDetail {

template <typename Interface>
[[nodiscard]] consteval auto ComputeInterfaceContractHash() -> uint64_t {
    static_assert(AuditInterfaceABI<Interface>());
    static_assert(!Reflect::HasVirtualBases<Interface>());
    return InterfaceSignatureHash<Interface>();
}

template <typename Interface>
inline constexpr uint64_t kInterfaceContractHash = ComputeInterfaceContractHash<Interface>();

template <typename... Interfaces>
[[nodiscard]] consteval auto ComputeCombinedContractHash() -> uint64_t {
    std::size_t hash = 0;
    (HashCombine(hash, kInterfaceContractHash<Interfaces>), ...);
    return hash;
}

template <typename... Interfaces>
inline constexpr uint64_t kCombinedContractHash = ComputeCombinedContractHash<Interfaces...>();

} // namespace TemplatedDetail

// Audited contract hash of an interface (delegates signature + recursive wire
// layout hashing to InterfaceSignatureHash in IObject.hpp after enforcing ABI
// compliance).
template <typename Interface>
[[nodiscard]] consteval auto InterfaceContractHash() -> uint64_t {
    return TemplatedDetail::kInterfaceContractHash<Interface>;
}

// Primary contract-hash trait for a COM interface. Interfaces whose methods
// return additional sub-interfaces or IArrayView<T> types specialize this trait
// to fold their full transitive closure via CombinedContractHash<...>().
// Shared by IServiceRegistry and deferred capability lookup.
template <typename Interface>
struct InterfaceContract {
    [[nodiscard]] static consteval auto Hash() noexcept -> uint64_t {
        return InterfaceContractHash<Interface>();
    }
};

template <typename Interface>
[[nodiscard]] consteval auto ContractHashOf() noexcept -> uint64_t {
    return InterfaceContract<Interface>::Hash();
}

template <typename... Interfaces>
    requires (sizeof...(Interfaces) >= 1)
[[nodiscard]] consteval auto CombinedContractHash() -> uint64_t {
    return TemplatedDetail::kCombinedContractHash<Interfaces...>;
}

template <auto Fn>
[[nodiscard]] consteval auto EntryPointContract() -> uint64_t {
    static_assert(AuditFunctionABI<Fn>());
    using Traits     = Reflect::FunctionTraits<Fn>;
    std::size_t hash = Hash64(MangleFunction<Fn>());
    // Find interface pointers inside inline wire records (e.g. Result<T*>).
    // Do not chase arbitrary pointers in those records, including self-links.
    const auto foldInterfaces = [&]<typename T>(auto&& self) consteval -> void {
        using Bare = std::remove_cvref_t<T>;
        if constexpr (std::is_pointer_v<Bare>) {
            using Target = std::remove_cv_t<std::remove_pointer_t<Bare>>;
            if constexpr (std::is_class_v<Target>) {
                static_assert(requires { sizeof(Target); }, "COM entry point contracts require complete class pointees.");
                if constexpr (requires { sizeof(Target); }) {
                    if constexpr (std::is_base_of_v<IObject, Target>) {
                        HashCombine(hash, InterfaceContractHash<Target>());
                    }
                }
            }
        } else if constexpr (std::is_bounded_array_v<Bare>) {
            self.template operator()<std::remove_extent_t<Bare>>(self);
        } else if constexpr (std::is_class_v<Bare> && std::is_standard_layout_v<Bare>) {
            Reflect::ForEachBase<Bare>([&]<typename Base>() consteval { self.template operator()<Base>(self); });
            Reflect::ForEachDeclaredFieldType<Bare>([&]<typename Field>(std::string_view) consteval { self.template operator()<Field>(self); });
        }
    };
    using Return = typename Traits::ReturnType;
    HashCombine(hash, WireContractHash<Return>());
    foldInterfaces.template operator()<Return>(foldInterfaces);
    [&]<typename... Args>(std::type_identity<std::tuple<Args...>>) consteval {
        const auto foldParameter = [&]<typename Arg>() consteval {
            HashCombine(hash, WireContractHash<Arg>());
            foldInterfaces.template operator()<Arg>(foldInterfaces);
            using Bare = std::remove_cvref_t<Arg>;
            if constexpr (std::is_pointer_v<Bare>) {
                using Target = std::remove_cv_t<std::remove_pointer_t<Bare>>;
                if constexpr (std::is_object_v<Target> && requires { sizeof(Target); }) {
                    if constexpr (std::is_standard_layout_v<Target>) {
                        HashCombine(hash, WireContractHash<Target>());
                        foldInterfaces.template operator()<Target>(foldInterfaces);
                    }
                }
            }
        };
        (foldParameter.template operator()<Args>(), ...);
    }(std::type_identity<typename Traits::ParameterTypes> {});
    return hash;
}

// Define and export one Seal specialization per entry point. The function pointer
// template argument encodes the full signature, including the return type.
// The seal is looked up but never called.
template <typename FnPtr, uint64_t ContractHolder>
struct Contract {
    static void Seal() noexcept;
};

template <auto Fn>
using EntryPointWitness = Contract<decltype(Fn), EntryPointContract<Fn>()>;

template <auto Fn, typename Library>
[[nodiscard]] auto ResolveVerifiedSymbol(const Library& library) noexcept -> decltype(Fn) {
    if (ResolveSymbol<&EntryPointWitness<Fn>::Seal>(library) == nullptr) {
        return nullptr;
    }
    return ResolveSymbol<Fn>(library);
}

} // namespace ZHLN::COM
