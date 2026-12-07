// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/IPlugin.hpp
//
// Binary-stable application layer interface for dynamically loaded plugins and
// reusable engine extensions (FreeCam, Screenshot, custom runtime tools).
//
// Each plugin shared library defines ZHLN::COM::CreateAppLayerRaw(config)
// returning COM::Result<IAppLayer*> by value with a refcount of 1 on success
// (adopt via COM::Ref<IAppLayer>::Adopt or CreateAppLayer). Hosts resolve the
// entry point dynamically using its consteval-mangled Itanium C++ ABI symbol
// (COM::kCreateAppLayerRawSymbol / COM::ResolveSymbol<&COM::CreateAppLayerRaw>(library)).

#include <Zahlen/Common.h>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/ItaniumMangle.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <expected>
#include <string_view>

namespace ZHLN {

struct IEngine;

struct IAppLayer : COM::IObject {
    virtual COM::Result<void> OnStart(IEngine* engine) noexcept                  = 0;
    virtual COM::Result<void> OnTick(IEngine* engine, float dt) noexcept         = 0;
    virtual COM::Result<void> OnBeforeRender(IEngine* engine, float dt) noexcept = 0;
    virtual COM::Result<void> OnAfterTick(IEngine* engine, float dt) noexcept    = 0;
    virtual void              OnStop(IEngine* engine) noexcept                   = 0;

  protected:
    ~IAppLayer() = default;
};

static_assert(COM::AuditInterfaceABI<IAppLayer>(), "IAppLayer violates the COM ABI rules.");

namespace COM {

// Exported by each plugin shared library (never by libzahlen_engine). Kept in
// ZHLN::COM for stable plugin version-script rules.
[[nodiscard]] ZHLN_EXPORT Result<IAppLayer*> CreateAppLayerRaw(const ChainInNode* config) noexcept;

static_assert(AuditFunctionABI<&CreateAppLayerRaw>(), "CreateAppLayerRaw violates the COM ABI rules.");

using CreateAppLayerRawFn = decltype(&CreateAppLayerRaw);

// NUL-terminated Itanium C++ ABI symbol name computed from CreateAppLayerRaw's
// signature (`kCreateAppLayerRawSymbol.data()` is safe to pass directly to dlsym).
inline constexpr std::string_view kCreateAppLayerRawSymbol = MangleFunction<&CreateAppLayerRaw>();

} // namespace COM

[[nodiscard]] inline auto CreateAppLayer(
    COM::CreateAppLayerRawFn factory, const COM::ChainInNode* config = nullptr
) noexcept -> std::expected<COM::Ref<IAppLayer>, COM::Error> {
    if (factory == nullptr) {
        return std::unexpected(COM::Error::NullArgument);
    }
    const COM::Result<IAppLayer*> created = factory(config);
    if (!created.HasValue()) {
        return std::unexpected(created.Error());
    }
    if (created.Value() == nullptr) {
        return std::unexpected(COM::Error::NullArgument);
    }
    return COM::Ref<IAppLayer>::Adopt(created.Value());
}

} // namespace ZHLN
