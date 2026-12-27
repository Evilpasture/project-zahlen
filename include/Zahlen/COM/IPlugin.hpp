// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/IPlugin.hpp
//
// The plugin ABI. A plugin is a shared library the host loads at runtime, and
// this header is the entire contract between them.
//
// A plugin implements IPlugin and exports exactly two symbols:
//
//   namespace ZHLN::COM {
//   ZHLN_EXPORT auto CreatePlugin(const ChainInNode* config, ILogger* logger) noexcept
//       -> Result<IPlugin*>;
//   template <>
//   ZHLN_EXPORT void EntryPointWitness<&CreatePlugin>::Seal() noexcept {}
//   }
//
// Both are ordinary C++. The first is the function the host calls; the second is
// an explicit specialization whose *mangled name* contains the hash of that
// exact signature, so a plugin compiled against a different IPlugin does not
// resolve the seal and is rejected at load time rather than called.
//
// A plugin that also wants a frame in its life implements whichever of
// IPluginTick / IPluginBeforeRender / IPluginAfterTick it needs and answers them
// from QueryInterface. A plugin that wants no frame at all -- a service provider,
// an importer, a console command set -- implements IPlugin and nothing else, and
// the host never calls into it between OnStart and OnStop.

#include <Zahlen/Common.h>
#include <Zahlen/COM/ICapabilityHost.hpp>
// Complete, not forward-declared: the entry-point seal hashes every interface
// pointer in CreatePlugin's signature, and hashing a forward declaration is not
// possible -- there is no virtual table to walk.
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/ItaniumMangle.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <expected>
#include <string_view>

namespace ZHLN {

// The whole of what a plugin must implement. Starting and stopping are the only
// lifecycle calls the host guarantees; anything per-frame is opt-in below.
//
// The host arrives as ICapabilityHost rather than IEngine because a plugin is
// loaded into a host, and there is more than one kind of host. IEngine and
// ILogicWorld both derive from ICapabilityHost, so the same plugin object is
// loadable into a full engine and into a headless simulation world, and asks for
// what it needs with Borrow rather than being told what it got.
struct IPlugin : COM::IObject {
    // Called once, before any other call into this plugin. `host` is borrowed
    // and outlives the plugin: do not Release it and do not store it beyond
    // OnStop. Returning an error aborts the load; the host calls OnStop only if
    // this returned success, so a plugin that fails here has nothing to undo.
    virtual COM::Result<void> OnStart(ICapabilityHost* host) noexcept = 0;

    // Called once, and only after a successful OnStart. Every service, system,
    // event subscription and callback this plugin registered must be undone
    // here, because the host may unload the library immediately afterwards and
    // any pointer it still holds into this plugin's code would dangle.
    virtual void OnStop(ICapabilityHost* host) noexcept = 0;

  protected:
    ~IPlugin() = default;
};

// Optional per-frame capabilities. The host discovers each one with
// QueryInterface after OnStart, so implementing none of them costs nothing: the
// host makes no per-frame call into the plugin at all.
//
// Implementing all three and IPluginTick is legal and each is called at its own
// point in the frame.

struct IPluginTick : COM::IObject {
    // Once per frame, after the engine has stepped and before rendering.
    virtual COM::Result<void> OnTick(ICapabilityHost* host, float dt) noexcept = 0;

  protected:
    ~IPluginTick() = default;
};

struct IPluginBeforeRender : COM::IObject {
    virtual COM::Result<void> OnBeforeRender(ICapabilityHost* host, float dt) noexcept = 0;

  protected:
    ~IPluginBeforeRender() = default;
};

struct IPluginAfterTick : COM::IObject {
    virtual COM::Result<void> OnAfterTick(ICapabilityHost* host, float dt) noexcept = 0;

  protected:
    ~IPluginAfterTick() = default;
};

static_assert(COM::AuditInterfaceABI<IPlugin>(), "IPlugin violates the COM ABI rules.");
static_assert(COM::AuditInterfaceABI<IPluginTick>(), "IPluginTick violates the COM ABI rules.");
static_assert(COM::AuditInterfaceABI<IPluginBeforeRender>(), "IPluginBeforeRender violates the COM ABI rules.");
static_assert(COM::AuditInterfaceABI<IPluginAfterTick>(), "IPluginAfterTick violates the COM ABI rules.");

namespace COM {

// Exported by each plugin shared library, never by libzahlen_engine.
//
// `config` is the plugin's own configuration chain, or nullptr for defaults. The
// plugin decodes it with DispatchInChain and rejects what it does not recognise
// rather than guessing. `logger` is the host's logger and is never required: a
// plugin that logs a configuration problem before returning an error must check
// it for null first, because the host may not have one yet.
//
// The returned IPlugin* carries one reference, already taken -- adopt it, do not
// AddRef it. A plugin that returns an error must have released everything it
// allocated, because no OnStop will follow.
[[nodiscard]] ZHLN_EXPORT Result<IPlugin*> CreatePlugin(const ChainInNode* config, ILogger* logger) noexcept;

static_assert(AuditFunctionABI<&CreatePlugin>(), "CreatePlugin violates the COM ABI rules.");

using CreatePluginFn = decltype(&CreatePlugin);

// NUL-terminated Itanium C++ ABI symbol name computed from CreatePlugin's
// signature (kCreatePluginSymbol.data() is safe to pass directly to dlsym).
inline constexpr std::string_view kCreatePluginSymbol = MangleFunction<&CreatePlugin>();

// There is no kCreatePluginSealSymbol here. Computing the seal's
// mangled name means writing EntryPointWitness<&CreatePlugin>::Seal, and naming
// that specialization instantiates it -- after which a plugin's own explicit
// specialization of the same member is ill-formed ("specialization after
// instantiation"). This header is included by every plugin, so it must never
// name the seal at all. The host, which never specializes it, computes the name
// where it loads plugins: MangleFunction<&COM::EntryPointWitness<&COM::CreatePlugin>::Seal>().

} // namespace COM

// Say why a configuration was rejected, on the logger the host handed over, if
// it handed one over. CreatePlugin returns one COM::Error ordinal, and an
// ordinal cannot say which field of which config struct the plugin refused. The
// log can, and a plugin that rejects its configuration silently leaves the user
// with an error code and nothing to act on.
//
// `logger` is nullable by contract: a host may be starting up before it has one.
inline void ReportPluginConfigError(ILogger* logger, std::string_view pluginName, COM::Error error) noexcept {
    if (logger == nullptr) {
        return;
    }
    ILogger::Error(
        logger,
        "plugin '{}' rejected its configuration: {}",
        pluginName,
        COM::FormatError(error));
}

// Verify a freshly returned plugin pointer before adopting it. A plugin built
// against a drifted IPlugin can still return a non-null pointer whose vtable is
// not the one this host expects; VerifyAndAdopt asks the plugin's own
// QueryInterface to confirm the identity first, so such a pointer is rejected
// instead of called through.
[[nodiscard]] inline auto CreatePluginFrom(
    COM::CreatePluginFn factory, const COM::ChainInNode* config = nullptr, ILogger* logger = nullptr
) noexcept -> std::expected<COM::Ref<IPlugin>, COM::Error> {
    if (factory == nullptr) {
        return std::unexpected(COM::Error::NullArgument);
    }
    const COM::Result<IPlugin*> created = factory(config, logger);
    if (!created.HasValue()) {
        return std::unexpected(created.Error());
    }
    if (created.Value() == nullptr) {
        return std::unexpected(COM::Error::NullArgument);
    }
    COM::Ref<IPlugin> plugin = COM::VerifyAndAdopt(created.Value());
    if (!plugin) {
        return std::unexpected(COM::Error::LayoutMismatch);
    }
    return plugin;
}

} // namespace ZHLN
