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
#include <string_view>
#include <type_traits>

namespace ZHLN::COM {

// Sealing an entry point is the only job this header has left.
//
// Interfaces are identified by InterfaceIdOf<Iface>() -- a hash of the canonical
// name plus InterfaceSignatureHash<Iface>() -- and that identity is checked
// wherever an interface is acquired: by QueryInterface, by
// ICapabilityHost::Borrow, by IServiceRegistry, and by VerifyAndAdopt on a
// pointer that crossed a DSO boundary. Nothing has to declare in advance what
// an interface might reach, so there is no InterfaceContract<T> and no
// transitive contract hash to keep in sync with the SDK.
//
// What remains is the seal on the exported function itself. That is the part a
// plugin author genuinely cannot be trusted to get right by accident: the seal
// is a symbol whose mangled name embeds both the exact function and the hash of
// its exact signature, so the plugin's entry point either resolves against the
// header set the host was built with, or does not resolve at all.

// EntryPointContract hashes everything a dlopen'd entry point's own signature
// pins: its mangled symbol, the wire hash of its return value and parameters,
// and, for every interface pointer that appears in them, that interface's
// InterfaceSignatureHash. It stops at the signature: a sub-interface a caller
// reaches afterwards is verified by QueryInterface when it is acquired, so
// adding an unrelated interface to the SDK never changes an existing entry
// point's seal.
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
                        static_assert(
                            AuditInterfaceABI<Target>(),
                            "A COM entry point names an interface that violates the COM ABI rules.");
                        HashCombine(hash, InterfaceSignatureHash<Target>());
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
