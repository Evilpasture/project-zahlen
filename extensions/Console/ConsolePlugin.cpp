// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Dynamically loadable COM::IPlugin for the Console extension. Wraps an
// application-owned ZHLN::GameConsole so a host can expose an in-game console
// through the standard plugin ABI (CreatePlugin + the EntryPointWitness seal).
//
// The console itself is in-memory state: the host pumps input and renders
// entries through the GameConsole API; the plugin layer owns the instance's
// lifetime and gates per-frame work through PluginConfig.

#include <Console/Console.hpp>

#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IPlugin.hpp>
#include <Zahlen/Common.h>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <new>
#include <type_traits>

namespace ZHLN::Console {

// Plugin-boundary configuration for the console layer. Kept out of the public
// extension headers so the extension itself knows nothing about the COM plugin
// ABI.
struct PluginConfig {
    bool enabled = true; // when false, OnTick is a no-op
};

} // namespace ZHLN::Console

namespace {

using namespace ZHLN;

class ConsolePlugin final : public COM::Implements<ConsolePlugin, IPlugin, IPluginTick> {
  public:
    explicit ConsolePlugin(Console::PluginConfig config) noexcept
        : _config(std::move(config)) {}

    auto OnStart(ICapabilityHost*) noexcept -> COM::Result<void> override {
        // GameConsole is default-constructed as a member; no engine state to
        // acquire. The host writes entries and reads history directly.
        return COM::Success;
    }

    auto OnTick(ICapabilityHost* host, float) noexcept -> COM::Result<void> override {
        if (host == nullptr) {
            return COM::Error::NullArgument;
        }
        if (!_config.enabled) {
            return COM::Success;
        }
        // Console input is pumped by the host through ConsoleDebugger::Execute
        // or its own UI; the layer only owns the instance here.
        (void)_console.ConsumeScroll();
        return COM::Success;
    }



    void OnStop(ICapabilityHost*) noexcept override {}

  private:
    GameConsole        _console {};
    Console::PluginConfig _config {};
};

} // namespace

namespace ZHLN::COM {

ZHLN_EXPORT auto CreatePlugin(const ChainInNode* config, ILogger* logger) noexcept -> Result<IPlugin*> {
    ZHLN::Console::PluginConfig parsed {};
    const auto                checked = DispatchInChain<ZHLN::Console::PluginConfig>(
        config,
        [&](const ZHLN::Console::PluginConfig& value) noexcept {
            parsed = value;
        });
    if (!checked.HasValue()) {
        ReportPluginConfigError(logger, "console", checked.Error());
        return checked.Error();
    }
    auto* instance = new (std::nothrow) ConsolePlugin(parsed);
    if (instance == nullptr) {
        return Error::AllocationFailed;
    }
    return static_cast<IPlugin*>(instance);
}

} // namespace ZHLN::COM

template <>
ZHLN_EXPORT void ZHLN::COM::EntryPointWitness<&ZHLN::COM::CreatePlugin>::Seal() noexcept {}
