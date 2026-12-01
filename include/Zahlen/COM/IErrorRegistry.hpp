// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/IErrorRegistry.hpp
//
// The error registry is a standalone refcounted COM object, created via
// CreateErrorRegistryRaw *before* CreateEngineRaw / CreateLogicWorldRaw and
// handed directly to them as a nullable IErrorRegistry* parameter. That
// ordering is the point: when engine creation fails, the caller still holds
// the registry and can Describe the returned ErrorCode. Registration copies
// every string into registry-owned storage, so a plugin may register its
// enums, be dlclosed, and leave no dangling pointers behind.

#include <Zahlen/Core/ErrorDescribe.hpp>
#include <Zahlen/COM/ErrorTypes.hpp>
#include <Zahlen/Common.h>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/Core/ErrorCode.hpp>
#include <Zahlen/Core/Hash.hpp>
#include <Zahlen/Core/Reflection/Core.hpp>
#include <Zahlen/Core/Reflection/Enums.hpp>
#include <array>
#include <cstdint>
#include <expected>
#include <type_traits>
#include <format>
#include <string>

namespace ZHLN::COM {

struct IErrorRegistry : IObject {
    // Copies categoryName and all entry strings. Re-registering the same
    // hash under the same name replaces the entry table (plugin reload);
    // the same hash under a *different* name is a hash collision and fails
    // with Error::InvalidArgument instead of silently dropping the category.
    virtual auto RegisterCategory(uint32_t categoryHash, StringView categoryName, Span<const ErrorEnumEntry> entries) noexcept
        -> Result<void>                                                                                  = 0;
    virtual bool UnregisterCategory(uint32_t categoryHash) noexcept                                      = 0;
    // Fails with Error::NotRegistered when the category -- or the enumerator
    // inside a known category -- was never registered, so callers can fall back
    // to the raw code (COM::DescribeError does exactly that) instead of
    // printing a description that says nothing.
    [[nodiscard]] virtual auto Describe(ErrorCode code) const noexcept -> Result<ErrorDescription>       = 0;
    // Attaches human context to a code that is being returned. `source` and
    // `detail` are borrowed for the duration of the call only: the registry
    // copies what it keeps, because the caller is typically a plugin that is
    // about to be unloaded.
    virtual void RecordDetail(ErrorCode code, LogSource source, StringView detail) noexcept              = 0;
    // Fails with Error::NotRegistered until this registry has recorded a detail.
    [[nodiscard]] virtual auto LastError() const noexcept -> Result<ErrorRecord>                         = 0;

  protected:
    ~IErrorRegistry() = default;
};

static_assert(AuditInterfaceABI<IErrorRegistry>(), "IErrorRegistry violates the COM ABI rules.");

[[nodiscard]] consteval auto ErrorRegistryContractHash() noexcept -> uint64_t {
    return InterfaceContractHash<IErrorRegistry>();
}

// Builds the wire table for an annotated enum in the caller's translation
// unit; only the finished table crosses the boundary.
template <typename E>
    requires std::is_enum_v<E>
consteval auto MakeEnumErrorTable() -> std::array<ErrorEnumEntry, Reflect::kEnumEntries<E>.size()> {
    constexpr auto&                                           src = Reflect::kEnumEntries<E>;
    std::array<ErrorEnumEntry, Reflect::kEnumEntries<E>.size()> out {};
    for (std::size_t i = 0; i < src.size(); ++i) {
        out[i] = ErrorEnumEntry {
            .value   = static_cast<uint32_t>(src[i].value),
            .name    = StringView(src[i].name),
            .message = StringView(!src[i].message.empty() ? src[i].message : src[i].name),
        };
    }
    return out;
}

// Registers enum E under the same category hash ErrorCode(E) computes.
template <typename E>
    requires std::is_enum_v<E>
[[nodiscard]] inline auto RegisterEnum(IErrorRegistry& registry) noexcept -> Result<void> {
    RegisterStaticErrorCategory<E>();
    static constexpr auto table = MakeEnumErrorTable<E>();
    return registry.RegisterCategory(
        Hash32(Reflect::ScopedTypeName<E>()),
        StringView(Reflect::ScopedTypeName<E>()),
        Span<const ErrorEnumEntry>(table.data(), table.size())
    );
}

// Exported by libzahlen_engine. Pass an optional `seed` registry to carry its
// last recorded error into the new registry. The returned registry has one
// reference, already taken -- adopt it, do not AddRef it.
ZHLN_API auto CreateErrorRegistryRaw(
    IErrorRegistry* seed         = nullptr,
    uint64_t        contractHash = ErrorRegistryContractHash()
) noexcept -> Result<IErrorRegistry*>;

static_assert(AuditFunctionABI<&CreateErrorRegistryRaw>(), "CreateErrorRegistryRaw violates the COM ABI rules.");

// One-shot human-readable rendering of an ErrorCode for CLI tools and
// test reports: "Category::Name: message", falling back to the raw code
// when the category is not registered. Prefer IErrorRegistry::Describe
// when a description struct is needed.
[[nodiscard]] inline auto DescribeError(const IErrorRegistry& registry, const ErrorCode code) -> std::string {
    const Result<ErrorDescription> desc = registry.Describe(code);
    if (desc.HasValue()) {
        return std::format("{}::{}: {}", std::string_view(desc.value.category),
                           std::string_view(desc.value.name), std::string_view(desc.value.message));
    }
    return std::format("error {:#010x}:{}", code.CategoryHash(), code.Value());
}

[[nodiscard]] inline auto CreateErrorRegistry(IErrorRegistry* seed = nullptr) noexcept
    -> std::expected<Ref<IErrorRegistry>, ErrorCode> {
    const Result<IErrorRegistry*> created = CreateErrorRegistryRaw(seed);
    if (!created.HasValue()) return std::unexpected(created.error);
    return Ref<IErrorRegistry>::Adopt(created.value);
}

} // namespace ZHLN::COM
