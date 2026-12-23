// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"
#include "Vulkan/Execution/GPUPayload.hpp"
#include <Zahlen/Core/Description.hpp>
#include <array>
#include <cstdint>
#include <span>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

namespace ZHLN::Vk {

struct ShaderDesc {
    const uint32_t* code        = nullptr;
    size_t          size        = 0;
    const char*     entry_point = nullptr;
};

namespace Declared {

template <ZHLN::StringLiteral Name, VkDescriptorType Type, uint32_t Set, uint32_t Binding>
struct ResourceSlot {
    static constexpr std::string_view name    = Name;
    static constexpr VkDescriptorType type    = Type;
    static constexpr uint32_t         set     = Set;
    static constexpr uint32_t         binding = Binding;
};

template <ZHLN::StringLiteral Name, uint32_t Set, uint32_t Binding>
struct SamplerSlot {
    static constexpr std::string_view name    = Name;
    static constexpr uint32_t         set     = Set;
    static constexpr uint32_t         binding = Binding;
};

} // namespace Declared

struct ResourceBindings {
    template <typename Program>
    using Of = typename Program::Resources;
};

struct SamplerBindings {
    template <typename Program>
    using Of = typename Program::Samplers;
};

// One member of a push block the module declares, as Slang reflected it. Kept
// as the record of what the shader takes; nothing compares it against a host
// struct any more (see PushConstantLayoutMatchesAll).
struct PushMember {
    const char* name   = nullptr;
    uint32_t    offset = 0;
    uint32_t    size   = 0;
};

template <typename Module>
concept DeclaresPushBlock = requires {
    Module::PushSize;
    Module::Push;
};

template <typename... Slots>
struct BindingList {
    static constexpr size_t count = sizeof...(Slots);

    [[nodiscard]] static constexpr auto Declares([[maybe_unused]] std::string_view name) noexcept -> bool {
        return ((Slots::name == name) || ...);
    }
};

template <typename List>
struct SlotsOf;
template <typename... Slots>
struct SlotsOf<BindingList<Slots...>> {
    using tuple = std::tuple<Slots...>;
};
template <typename List>
using SlotsOfT = typename SlotsOf<List>::tuple;

template <typename Half, typename Program>
using DeclaredList = typename Half::template Of<Program>;

template <typename T>
concept ShaderProgram = requires {
    typename T::Resources;
    typename T::Samplers;
    { T::EntryPoint } -> std::convertible_to<std::string_view>;
    { T::Stage } -> std::convertible_to<VkShaderStageFlagBits>;
    { T::Path } -> std::convertible_to<const char*>;
    { T::Bytes() } -> std::same_as<std::span<const uint8_t>>;
};

// The one check left at a push site: the payload is a byte copyable GPU type.
//
// It used to be a layout comparison -- every field of the host struct matched
// by name, offset and size against the push block Slang reflected. That
// comparison could only fail when the struct was written by hand, and the
// structs are not: PassPayloads.hpp aliases the generated types, so the engine
// was checking Slang's reflection against Slang's reflection. What a host
// struct can still get wrong is being unsafe to hand to vkCmdPushDataEXT, and
// that is what this asserts.
//
// The payload's size bound is not a property of the RHI and does not live here:
// it is the scene blob's prefix, GPUABI::ScenePassPayload (src/Render/GPUABI.hpp),
// asserted where each payload type is declared.
template <typename CppPush, ShaderProgram... Modules>
[[nodiscard]] consteval auto PushConstantLayoutMatchesAll() noexcept -> bool {
    static_assert(
        sizeof...(Modules) > 0, "name the shader module(s) this push struct is written for: PushConstantLayoutMatchesAll<PushT, Shaders::Modules::X>()"
    );
    static_assert(
        (DeclaresPushBlock<Modules> || ...), "none of the named shader modules declares a push-constant block: the bytes would be written for no one"
    );
    static_assert(GpuTriviallyCopyable<CppPush>, "a push payload is copied to the device as bytes: it must be trivially copyable and standard-layout");
    return true;
}

namespace TemplatedDetail {

template <typename Set, typename Half, ZHLN::StringLiteral Name>
struct UndeclaredBinding;

template <typename Set, typename Half, typename Program, uint32_t Binding>
struct UnspelledBinding;

template <typename Set, typename Half, typename Program, uint32_t Binding, bool Spelled>
struct DeclarationSpelledBy;
template <typename Set, typename Half, typename Program, uint32_t Binding>
struct DeclarationSpelledBy<Set, Half, Program, Binding, true> {};

template <typename Slot>
[[nodiscard]] consteval auto IsUnreadSlot() noexcept -> bool {
    if constexpr (requires { Slot::unread; }) {
        return Slot::unread;
    } else {
        return false;
    }
}

template <typename Half, typename Program, typename Slot>
[[nodiscard]] consteval auto SlotIsDeclared() noexcept -> bool {
    if constexpr (IsUnreadSlot<Slot>()) {
        return true;
    } else {
        return DeclaredList<Half, Program>::Declares(Slot::name);
    }
}

template <typename Half, typename Program, typename... Slots>
[[nodiscard]] consteval auto DeclaredSlotMask() noexcept -> uint64_t {
    uint64_t mask  = 0;
    uint32_t index = 0;
    ((mask |= SlotIsDeclared<Half, Program, Slots>() ? (uint64_t {1} << index) : uint64_t {0}, ++index), ...);
    return mask;
}

template <typename Set, typename Half, uint64_t Mask, typename... Slots, size_t... Index>
consteval void RequireDeclaredBits(std::index_sequence<Index...>) {
    (static_cast<void>(sizeof(std::conditional_t<((Mask >> Index) & 1u) != 0, std::true_type, UndeclaredBinding<Set, Half, Slots...[Index] ::literal>>)), ...);
}

template <typename DeclaredSlot, typename... Slots>
[[nodiscard]] consteval auto SpellsDeclaredSlot() noexcept -> bool {
    return ((Slots::name == DeclaredSlot::name) || ...) || (IsUnreadSlot<Slots>() || ...);
}

template <typename Set, typename Half, typename Program, typename... Slots, size_t... Index>
consteval void RequireSpelledBindings(std::index_sequence<Index...> /*unused*/) {
    using List = DeclaredList<Half, Program>;
    [&]<typename... Declared>(std::type_identity<std::tuple<Declared...>>) {
        // A write block spells only the bindings of the set it fills (Set 0).
        // Declarations of the module's other sets are served by
        // shared mapping bundles at pipeline build (VUID-...-11312), never by
        // this per-pass slot list, so they must not be forced into it.
        (static_cast<void>(sizeof(
             DeclarationSpelledBy < Set, Half, Program, Declared...[Index] ::binding,
             (Declared...[Index] ::set != 0) || SpellsDeclaredSlot<Declared...[Index], Slots...>() >
         )),
         ...);
    }(std::type_identity<SlotsOfT<List>> {});
}

template <typename Set, typename Half, ShaderProgram Program, typename... Slots>
[[nodiscard]] consteval auto SpellsEveryDeclaration() -> bool {
    constexpr size_t declared = DeclaredList<Half, Program>::count;
    RequireSpelledBindings<Set, Half, Program, Slots...>(std::make_index_sequence<declared> {});
    return true;
}

template <typename Check, typename DeclaredSlot, typename WriteSlot>
[[nodiscard]] consteval auto DeclaredSlotHoldsCheck() noexcept -> bool {
    if constexpr (DeclaredSlot::name == WriteSlot::name) {
        return Check::template Holds<DeclaredSlot, WriteSlot>();
    } else {
        return true;
    }
}

template <typename Check, typename List, typename WriteSlot, size_t... Index>
[[nodiscard]] consteval auto CheckDeclaredSlotsAt(std::index_sequence<Index...>) noexcept -> bool {
    return [&]<typename... Declared>(std::type_identity<std::tuple<Declared...>>) {
        return (DeclaredSlotHoldsCheck<Check, Declared...[Index], WriteSlot>() && ...);
    }(std::type_identity<SlotsOfT<List>> {});
}

template <typename Check, typename Half, typename Program, typename WriteSlot>
[[nodiscard]] consteval auto ModuleSatisfiesCheck() noexcept -> bool {
    if constexpr (IsUnreadSlot<WriteSlot>()) {
        return true;
    } else {
        using List = DeclaredList<Half, Program>;
        return CheckDeclaredSlotsAt<Check, List, WriteSlot>(std::make_index_sequence<List::count> {});
    }
}

template <typename Check, typename Half, typename Program, typename... Slots>
[[nodiscard]] consteval auto ModuleSatisfiesChecks() noexcept -> bool {
    return (ModuleSatisfiesCheck<Check, Half, Program, Slots>() && ...);
}

template <typename DeclaredSlot, typename RegistryEntry, size_t N>
[[nodiscard]] consteval auto SlotMatchesDescriptorLayout(
    uint32_t expectedSet, std::string_view prefix, const std::array<RegistryEntry, N>& registryMeta
) noexcept -> bool {
    if (DeclaredSlot::name.starts_with(prefix)) {
        if (DeclaredSlot::set != expectedSet) {
            return false;
        }
        const std::string_view fieldName = DeclaredSlot::name.substr(prefix.size());
        for (const auto& entry: registryMeta) {
            if (entry.name == fieldName) {
                return DeclaredSlot::binding == entry.binding;
            }
        }
        return false;
    }
    // Non-prefix bindings belong to the pass's own Set 0 table; if one drifts
    // to another set it escapes RequireSpelledBindings (which skips set != 0).
    return DeclaredSlot::set == 0;
}

template <typename Half, typename Program, typename RegistryEntry, size_t N>
[[nodiscard]] consteval auto ListBindingsMatch(
    [[maybe_unused]] uint32_t                            expectedSet,
    [[maybe_unused]] std::string_view                    prefix,
    [[maybe_unused]] const std::array<RegistryEntry, N>& registryMeta
) noexcept -> bool {
    using List = DeclaredList<Half, Program>;
    return [&]<typename... Declared>(std::type_identity<std::tuple<Declared...>>) constexpr -> bool {
        return (SlotMatchesDescriptorLayout<Declared>(expectedSet, prefix, registryMeta) && ...);
    }(std::type_identity<SlotsOfT<List>> {});
}

} // namespace TemplatedDetail

template <ShaderProgram... Programs>
struct ShaderSet {
    static constexpr uint32_t programCount = sizeof...(Programs);

    template <typename Half>
    [[nodiscard]] static consteval auto Declares([[maybe_unused]] std::string_view name) -> bool {
        return (DeclaredList<Half, Programs>::Declares(name) || ...);
    }

    template <typename Half, typename... Slots>
    [[nodiscard]] static consteval auto SpellsDeclaredNames() -> bool {
        constexpr uint64_t mask = (TemplatedDetail::DeclaredSlotMask<Half, Programs, Slots...>() | ...);
        TemplatedDetail::RequireDeclaredBits<ShaderSet, Half, mask, Slots...>(std::index_sequence_for<Slots...> {});
        return true;
    }

    template <typename Half, typename... Slots>
    [[nodiscard]] static consteval auto DeclarationsAreSpelled() -> bool {
        return (TemplatedDetail::SpellsEveryDeclaration<ShaderSet, Half, Programs, Slots...>() && ...);
    }

    template <typename Half, typename Check, typename... Slots>
    [[nodiscard]] static consteval auto DeclarationsHold() -> bool {
        return (TemplatedDetail::ModuleSatisfiesChecks<Check, Half, Programs, Slots...>() && ...);
    }

    template <typename RegistryEntry, size_t N>
    [[nodiscard]] static consteval auto BindingsMatch(
        uint32_t expectedSet, std::string_view prefix, const std::array<RegistryEntry, N>& registryMeta
    ) noexcept -> bool {
        return (
            (TemplatedDetail::ListBindingsMatch<ResourceBindings, Programs>(expectedSet, prefix, registryMeta) &&
             TemplatedDetail::ListBindingsMatch<SamplerBindings, Programs>(expectedSet, prefix, registryMeta)) &&
            ...
        );
    }

    template <typename CppPush>
    [[nodiscard]] static consteval auto PushLayoutMatches() -> bool {
        return PushConstantLayoutMatchesAll<CppPush, Programs...>();
    }

    template <typename Pass, typename... Args>
    static void DispatchHeapIndexed(Pass& pass, Args&&... args) noexcept {
        pass.template DispatchHeapIndexedThreads<Programs...>(std::forward<Args>(args)...);
    }
};

template <typename T>
concept ShaderProgramSet = requires {
    { T::programCount } -> std::convertible_to<uint32_t>;
    { T::template Declares<ResourceBindings>(std::string_view {}) } -> std::same_as<bool>;
};

template <typename Set, typename Half, typename... Slots>
[[nodiscard]] consteval auto NamesAreDeclared() noexcept -> bool {
    static_assert(ShaderProgramSet<Set>, "a descriptor write names a set of shader programs (ShaderProgram.hpp): Vk::ShaderSet<...>");
    return Set::template SpellsDeclaredNames<Half, Slots...>();
}

template <typename Set, typename Half, typename... Slots>
[[nodiscard]] consteval auto NamesCoverDeclarations() noexcept -> bool {
    static_assert(ShaderProgramSet<Set>, "a descriptor write names a set of shader programs (ShaderProgram.hpp): Vk::ShaderSet<...>");
    return Set::template DeclarationsAreSpelled<Half, Slots...>();
}

template <typename... Slots>
[[nodiscard]] consteval auto NamesAreDistinct() noexcept -> bool {
    constexpr std::array<std::string_view, sizeof...(Slots)> spelled {Slots::name...};
    for (size_t i = 0; i < spelled.size(); ++i) {
        for (size_t j = i + 1; j < spelled.size(); ++j) {
            if (spelled[i] == spelled[j]) {
                return false;
            }
        }
    }
    return true;
}

template <typename Set, typename Half, typename Check, typename... Slots>
[[nodiscard]] consteval auto DeclarationsSatisfy() noexcept -> bool {
    static_assert(ShaderProgramSet<Set>, "a descriptor write names a set of shader programs (ShaderProgram.hpp): Vk::ShaderSet<...>");
    return Set::template DeclarationsHold<Half, Check, Slots...>();
}

template <ShaderProgram Program, typename RegistryEntry, size_t N>
[[nodiscard]] consteval auto ProgramBindingsMatch(
    uint32_t expectedSet, std::string_view prefix, const std::array<RegistryEntry, N>& registryMeta
) noexcept -> bool {
    return TemplatedDetail::ListBindingsMatch<ResourceBindings, Program>(expectedSet, prefix, registryMeta) &&
           TemplatedDetail::ListBindingsMatch<SamplerBindings, Program>(expectedSet, prefix, registryMeta);
}

template <ShaderProgram... Programs, typename RegistryEntry, size_t N>
[[nodiscard]] consteval auto ProgramsBindingsMatch(
    uint32_t expectedSet, std::string_view prefix, const std::array<RegistryEntry, N>& registryMeta
) noexcept -> bool {
    return (ProgramBindingsMatch<Programs>(expectedSet, prefix, registryMeta) && ...);
}

template <ShaderProgram Program>
[[nodiscard]] auto CreateShaderDesc() noexcept -> ShaderDesc {
    const std::span<const uint8_t> bytes      = Program::Bytes();
    const std::string_view         entryPoint = Program::EntryPoint;
    return ShaderDesc {
        .code        = std::bit_cast<const uint32_t*>(bytes.data()),
        .size        = bytes.size_bytes(),
        .entry_point = entryPoint.data(),
    };
}

template <ShaderProgram Program>
[[nodiscard]] consteval auto StageOf() noexcept -> VkShaderStageFlagBits {
    return Program::Stage;
}

} // namespace ZHLN::Vk
