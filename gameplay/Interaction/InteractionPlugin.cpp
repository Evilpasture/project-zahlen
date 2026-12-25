// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Dynamically loadable COM::IPlugin for the Interaction gameplay subsystem.
// Wraps ZHLN::Interaction::Layer so hosts can load trigger volumes, pickups,
// containers, and usables across the standard plugin ABI without linking
// zahlen_interaction.

#include <Interaction/System.hpp>

#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IPlugin.hpp>
#include <Zahlen/Common.h>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <new>
#include <type_traits>

namespace ZHLN::Interaction {

struct PluginConfig {
    bool enabled = true;
};

static_assert(std::is_standard_layout_v<PluginConfig> && std::is_trivially_copyable_v<PluginConfig>);

} // namespace ZHLN::Interaction

namespace {

using namespace ZHLN;

class InteractionPlugin final : public COM::Implements<InteractionPlugin, IPlugin, IPluginTick> {
  public:
    explicit InteractionPlugin(Interaction::PluginConfig config) noexcept
        : _config(config) {}

    auto OnStart(ICapabilityHost* host) noexcept -> COM::Result<void> override {
        if (host == nullptr) {
            return COM::Error::NullArgument;
        }
        // Preserve the old disabled-plugin behavior: a disabled layer neither
        // schedules movement systems nor runs the deferred I/O pass.
        if (!_config.enabled) {
            return COM::Success;
        }
        // Start registers the door/button movement systems. OnTick drains
        // their output events and runs the deferred dynamic I/O pass. No core
        // engine interface is registered into the service registry.
        IEngine* engine = host->Borrow<IEngine>();
        if (engine == nullptr) {
            return COM::Error::UnsupportedExtension;
        }
        return _layer.Start(*engine);
    }

    auto OnTick(ICapabilityHost* host, float dt) noexcept -> COM::Result<void> override {
        if (host == nullptr) {
            return COM::Error::NullArgument;
        }
        if (!_config.enabled) {
            return COM::Success;
        }
        IEngine* engine = host->Borrow<IEngine>();
        if (engine == nullptr) {
            return COM::Error::UnsupportedExtension;
        }
        _layer.Tick(*engine, dt);
        return COM::Success;
    }



    void OnStop(ICapabilityHost* host) noexcept override {
        _layer.Stop(host != nullptr ? host->Borrow<IEngine>() : nullptr);
    }

  private:
    Interaction::Layer        _layer {};
    Interaction::PluginConfig _config {};
};

} // namespace

namespace ZHLN::COM {

ZHLN_EXPORT auto CreatePlugin(const ChainInNode* config, ILogger* logger) noexcept -> Result<IPlugin*> {
    ZHLN::Interaction::PluginConfig parsed {};
    const auto                      checked = DispatchInChain<ZHLN::Interaction::PluginConfig>(
        config,
        [&](const ZHLN::Interaction::PluginConfig& value) noexcept {
            parsed = value;
        });
    if (!checked.HasValue()) {
        ReportPluginConfigError(logger, "interaction", checked.Error());
        return checked.Error();
    }
    auto* instance = new (std::nothrow) InteractionPlugin(parsed);
    if (instance == nullptr) {
        return Error::AllocationFailed;
    }
    return static_cast<IPlugin*>(instance);
}

} // namespace ZHLN::COM

template <>
ZHLN_EXPORT void ZHLN::COM::EntryPointWitness<&ZHLN::COM::CreatePlugin>::Seal() noexcept {}
