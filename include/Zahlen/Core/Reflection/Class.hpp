// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Core/Reflection/Annotations.hpp>
#include <Zahlen/Core/Reflection/Core.hpp>
#include <array>
#include <cstddef>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace ZHLN::Reflect {

#if ZHLN_REFLECTION_AVAILABLE

namespace TemplatedDetail {

template <typename T>
consteval auto MembersOf() {
    return DefineStaticArray(std::meta::members_of(std::meta::dealias(^^std::remove_cvref_t<T>), std::meta::access_context::current()));
}

template <typename T>
consteval auto BasesOf() {
    return DefineStaticArray(std::meta::bases_of(^^std::remove_cvref_t<T>, std::meta::access_context::current()));
}

// Builds MethodSignature<Return, Noexcept, Parameters...> for one reflected
// member function. Parameters cannot be expanded into a template argument
// list by a fold, so the argument list is assembled as reflections and
// substituted in one step. The implicit object parameter is not included.
template <template <typename, bool, typename...> class Signature>
consteval auto SignatureOf(std::meta::info member) -> std::meta::info {
    std::vector<std::meta::info> arguments;
    arguments.push_back(std::meta::dealias(std::meta::return_type_of(member)));
    arguments.push_back(std::meta::reflect_constant(std::meta::is_noexcept(member)));
    for (auto parameter: std::meta::parameters_of(member)) {
        arguments.push_back(std::meta::dealias(std::meta::type_of(parameter)));
    }
    return std::meta::substitute(^^Signature, arguments);
}

template <typename T>
constexpr auto ToTuple(T&& obj) {
    if constexpr (requires { std::tuple_size<std::decay_t<T>>::value; }) {
        return std::forward<T>(obj);
    } else {
        return std::make_tuple(std::forward<T>(obj));
    }
}

template <typename T>
struct MethodCollector {
    static consteval auto get_count() -> std::size_t {
        std::size_t c = 0;
        for (auto m: MembersOf<T>()) {
            if (std::meta::is_function(m) && std::meta::has_identifier(m)) {
                ++c;
            }
        }
        return c;
    }

    static constexpr std::size_t count = get_count();

    static consteval auto get_methods() {
        std::array<std::meta::info, count> methods {};
        std::size_t                        idx = 0;
        for (auto m: MembersOf<T>()) {
            if (std::meta::is_function(m) && std::meta::has_identifier(m)) {
                methods[idx++] = m;
            }
        }
        return methods;
    }

    static constexpr auto method_handles = get_methods();
};

template <std::meta::info EntityInfo, std::size_t Index>
consteval auto ExtractAnnotationConstantAt() {
    constexpr auto annotation = std::meta::annotations_of(EntityInfo)[Index];
    constexpr auto type       = std::meta::remove_const(std::meta::dealias(std::meta::type_of(annotation)));
    using AnnotationType      = typename[:type:];
    return std::meta::extract<AnnotationType>(annotation);
}

template <std::meta::info EntityInfo>
consteval auto EntityAnnotationCount() -> std::size_t {
    return std::meta::annotations_of(EntityInfo).size();
}

template <typename T>
consteval auto TypeAnnotationCount() -> std::size_t {
    return std::meta::annotations_of(std::meta::dealias(^^std::remove_cvref_t<T>)).size();
}

template <typename T, std::size_t Index>
consteval auto ExtractTypeAnnotationConstantAt() {
    constexpr auto entity = std::meta::dealias(^^std::remove_cvref_t<T>);
    return ExtractAnnotationConstantAt<entity, Index>();
}

} // namespace TemplatedDetail

template <typename T, typename F>
constexpr void ForEachTypeAnnotationConstant(F&& f) {
    constexpr std::size_t count = TemplatedDetail::TypeAnnotationCount<T>();
    [&]<std::size_t... Is>(std::index_sequence<Is...>) {
        (f.template operator()<TemplatedDetail::ExtractTypeAnnotationConstantAt<T, Is>()>(), ...);
    }(std::make_index_sequence<count> {});
}

template <typename T, typename F>
constexpr void ForEachMemberFunction(F&& f) {
    [:Expand(TemplatedDetail::MembersOf<T>()):] >> [&]<auto member>() -> auto {
        if constexpr (std::meta::is_function(member) && std::meta::has_identifier(member)) {
            f.template operator()<member>();
        }
    };
}

// The same enumeration narrowed to the virtual members. Whether a function is
// virtual is a language property, not a policy: a caller decides what to do
// with the distinction.
template <typename T, typename F>
constexpr void ForEachVirtualMemberFunction(F&& f) {
    [:Expand(TemplatedDetail::MembersOf<T>()):] >> [&]<auto member>() -> auto {
        if constexpr (std::meta::is_function(member) && std::meta::has_identifier(member) && std::meta::is_virtual(member)) {
            f.template operator()<member>();
        }
    };
}

// True when any virtual member function declared by T ends with `suffix`.
template <typename T>
consteval auto HasVirtualMemberWithSuffix(std::string_view suffix) noexcept -> bool {
    bool found = false;
    ForEachVirtualMemberFunction<T>([&]<auto member>() -> auto {
        if (std::meta::identifier_of(member).ends_with(suffix)) {
            found = true;
        }
    });
    return found;
}

// A domain-neutral description of one reflected member function. Consumers
// decide what a return type or a noexcept bit means; this library does not.
template <typename Return, bool Noexcept, typename... Parameters>
struct MethodSignature {
    using ReturnType = Return;
    // Declaration order, no implicit object parameter, top-level aliases
    // resolved. A consumer decides what the types mean.
    using ParameterTypes = std::tuple<Parameters...>;

    static constexpr bool        IsNoexcept     = Noexcept;
    static constexpr std::size_t ParameterCount = sizeof...(Parameters);
};

template <typename T, typename F>
constexpr void ForEachMethodSignature(F&& f) {
    ForEachMemberFunction<T>([&]<auto member>() -> auto {
        if constexpr (!std::meta::is_special_member_function(member)) {
            f.template operator()<typename[:TemplatedDetail::SignatureOf<MethodSignature>(member):]>();
        }
    });
}

template <typename T, typename F>
constexpr void ForEachVirtualMethodSignature(F&& f) {
    ForEachVirtualMemberFunction<T>([&]<auto member>() -> auto {
        if constexpr (!std::meta::is_special_member_function(member)) {
            f.template operator()<typename[:TemplatedDetail::SignatureOf<MethodSignature>(member):]>();
        }
    });
}

// Enumerate declared field types (including private fields), without requiring
// an instance or exposing reflection handles to the caller.
template <typename T, typename F>
consteval void ForEachDeclaredFieldType(F&& f) {
    constexpr auto members = TemplatedDetail::DefineStaticArray(std::meta::nonstatic_data_members_of(^^T, std::meta::access_context::unchecked()));
    if constexpr (!members.empty()) {
        [:Expand(members):] >> [&]<auto Member>() consteval {
            using Field = typename[:std::meta::dealias(std::meta::type_of(Member)):];
            f.template operator()<Field>(std::meta::identifier_of(Member));
        };
    }
}

// As above for virtual methods. The additional type is the declared function
// type, retaining qualifiers that the portable MethodSignature does not model.
template <typename T, typename F>
consteval void ForEachNamedVirtualMethodSignature(F&& f) {
    ForEachVirtualMemberFunction<T>([&]<auto Member>() consteval {
        if constexpr (!std::meta::is_special_member_function(Member)) {
            using Signature    = typename[:TemplatedDetail::SignatureOf<MethodSignature>(Member):];
            using DeclaredType = typename[:std::meta::type_of(Member):];
            f.template operator()<Signature, DeclaredType>(std::meta::identifier_of(Member));
        }
    });
}

template <typename T>
consteval auto BaseClasses() {
    return std::meta::bases_of(^^std::remove_cvref_t<T>, std::meta::access_context::current());
}

template <typename T>

consteval auto HasVirtualBases() -> bool {
    using U [[maybe_unused]] = std::remove_cvref_t<T>;

    for (auto base: std::meta::bases_of(^^U, std::meta::access_context::current())) {
        if (std::meta::is_virtual(base)) {
            return true;
        }
    }

    return false;
}

template <typename T, typename F>
constexpr void ForEachBase(F&& f) {
    if constexpr (!TemplatedDetail::BasesOf<T>().empty()) {
        [:Expand(TemplatedDetail::BasesOf<T>()):] >> [&]<auto base>() -> auto { f.template operator()<typename[:std::meta::type_of(base):]>(); };
    }
}

template <typename T>
consteval auto MemberFunctionCount() -> std::size_t {
    std::size_t count = 0;
    for (auto m: TemplatedDetail::MembersOf<T>()) {
        if (std::meta::is_function(m) && std::meta::has_identifier(m)) {
            ++count;
        }
    }
    return count;
}

template <typename T>
consteval auto MemberFunctionNames() {
    constexpr std::size_t count = MemberFunctionCount<T>();
    return []<std::size_t... Is>(std::index_sequence<Is...>) -> auto {
        std::array<std::string_view, count> names {};
        [[maybe_unused]] std::size_t        idx = 0;
        (
            [&] -> auto {
                constexpr auto member = TemplatedDetail::MembersOf<T>()[Is];
                if constexpr (std::meta::is_function(member) && std::meta::has_identifier(member)) {
                    names[idx++] = std::meta::identifier_of(member);
                }
            }(),
            ...);
        return names;
    }(std::make_index_sequence<TemplatedDetail::MembersOf<T>().size()>());
}

template <typename T, typename F>
constexpr void ForEachNestedType(F&& f) {
    [:Expand(TemplatedDetail::MembersOf<T>()):] >> [&]<auto member>() -> auto {
        if constexpr (std::meta::is_type(member)) {
            using NestedType = typename[:member:];
            if constexpr (std::is_class_v<NestedType>) {
                f.template operator()<NestedType>();
            }
        }
    };
}

template <typename T, typename F>
constexpr void ForEachMethodPointer(F&& f) {
    [:Expand(TemplatedDetail::MembersOf<T>()):] >> [&]<auto member>() -> auto {
        if constexpr (std::meta::is_function(member) && std::meta::has_identifier(member)) {
            constexpr auto pmf = &[:member:];
            if constexpr (std::is_member_function_pointer_v<decltype(pmf)>) {
                constexpr std::string_view name = std::meta::identifier_of(member);
                f(name, pmf);
            }
        }
    };
}

template <typename T, std::meta::info MemberInfo>
struct ReflectedMethod {
    static constexpr std::string_view name  = std::meta::identifier_of(MemberInfo);
    static constexpr std::size_t      arity = std::meta::parameters_of(MemberInfo).size();
    using ReturnType                        = typename[:std::meta::return_type_of(MemberInfo):];

    template <std::size_t Index>
    using ParameterType = typename[:std::meta::type_of(std::meta::parameters_of(MemberInfo)[Index]):];

    template <typename Receiver, typename... Args>
    static constexpr decltype(auto) Invoke(Receiver&& receiver, Args&&... args) {
        return (std::forward<Receiver>(receiver).[:MemberInfo:])(std::forward<Args>(args)...);
    }

    template <typename F>
    static consteval void ForEachAnnotationType(F&& f) {
        Reflect::ForEachAnnotationType<MemberInfo>(std::forward<F>(f));
    }

    static constexpr std::size_t annotationCount = TemplatedDetail::EntityAnnotationCount<MemberInfo>();

    template <std::size_t Index>
    static consteval auto AnnotationConstantAt() {
        return TemplatedDetail::ExtractAnnotationConstantAt<MemberInfo, Index>();
    }

    template <typename F>
    static constexpr void ForEachAnnotationConstant(F&& f) {
        [&]<std::size_t... Is>(std::index_sequence<Is...>) {
            (f.template operator()<AnnotationConstantAt<Is>()>(), ...);
        }(std::make_index_sequence<annotationCount> {});
    }
};

template <typename T, std::meta::info CtorInfo>
struct ReflectedConstructor {
    static constexpr std::size_t arity = std::meta::parameters_of(CtorInfo).size();

    template <std::size_t Index>
    using ParameterType = typename[:std::meta::type_of(std::meta::parameters_of(CtorInfo)[Index]):];
};

template <typename T, typename F>
constexpr void ForEachReflectedConstructor(F&& f) {
    [:Expand(TemplatedDetail::MembersOf<T>()):] >> [&]<auto member>() -> auto {
        if constexpr (std::meta::is_constructor(member) && !std::meta::is_copy_constructor(member) && !std::meta::is_move_constructor(member)) {
            f.template operator()<ReflectedConstructor<T, member>>();
        }
    };
}

template <typename T, typename F>
constexpr void ForEachReflectedMethod(F&& f) {
    [:Expand(TemplatedDetail::MembersOf<T>()):] >> [&]<auto member>() -> auto {
        if constexpr (
            std::meta::is_function(member) && std::meta::has_identifier(member) && !std::meta::is_static_member(member) &&
            !std::meta::is_special_member_function(member) && !std::meta::is_operator_function(member)
        ) {
            f.template operator()<ReflectedMethod<T, member>>();
        }
    };
}

template <typename T>
constexpr auto CollectMethodResults(const T& inst) {
    using Collector = TemplatedDetail::MethodCollector<std::remove_cvref_t<T>>;
    return [&]<size_t... Is>(std::index_sequence<Is...>) -> auto {
        return std::tuple_cat(TemplatedDetail::ToTuple((inst.[:Collector::method_handles[Is]:]()))...);
    }(std::make_index_sequence<Collector::count> {});
}

#endif

namespace TemplatedDetail {

#if ZHLN_REFLECTION_AVAILABLE
consteval auto InfoIsInStdNamespace(std::meta::info info) noexcept -> bool {
    auto cur = std::meta::dealias(info);
    while (cur != ^^:: && HasParent(cur)) {
        cur = std::meta::parent_of(cur);
        if (cur == ^^std) {
            return true;
        }
        if (std::meta::is_namespace(cur) && std::meta::has_identifier(cur) && std::meta::identifier_of(cur) == "std" &&
            HasParent(cur) && std::meta::parent_of(cur) == ^^::) {
            return true;
        }
    }
    return false;
}

template <typename T>
consteval auto UncheckedDataMembersOf() {
    return DefineStaticArray(
        std::meta::nonstatic_data_members_of(std::meta::dealias(^^std::remove_cvref_t<T>), std::meta::access_context::unchecked())
    );
}
#endif

} // namespace TemplatedDetail

template <typename T>
[[nodiscard]] consteval auto IsInStdNamespace() noexcept -> bool {
    using Bare = std::remove_cv_t<T>;
    if constexpr (!std::is_class_v<Bare> && !std::is_union_v<Bare>) {
        return false;
    }
#if ZHLN_REFLECTION_AVAILABLE
    else {
        return TemplatedDetail::InfoIsInStdNamespace(^^Bare);
    }
#else
    else {
        return false;
    }
#endif
}

template <typename T, typename F>
constexpr void ForEachDataMemberType(F&& f) {
#if ZHLN_REFLECTION_AVAILABLE
    [:Expand(TemplatedDetail::UncheckedDataMembersOf<T>()):] >> [&]<auto member>() -> auto {
        using MemT = typename[:std::meta::type_of(member):];
        f.template operator()<MemT>();
    };
#else
    (void)f;
#endif
}

template <typename T>
constexpr auto HasBases() -> bool {
    return !BaseClasses<T>().empty();
}

} // namespace ZHLN::Reflect
