// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Dynamically loadable COM::IPlugin for the Animation extension. Wraps
// ZHLN::Animation::Layer so a host can start, tick and stop animation through
// the standard plugin ABI (CreatePlugin + the EntryPointWitness seal).
//
// Configuration arrives through a ChainInNode payload (PluginConfig); an
// absent or empty chain means default configuration. The layer ticks the
// animation context every frame and releases it on stop.

#include <Animation/System.hpp>

#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IPlugin.hpp>
#include <Zahlen/Common.h>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <new>
#include <type_traits>

namespace ZHLN::Animation {

// Plugin-boundary configuration for the animation layer. Kept out of the
// public extension headers so the extension itself knows nothing about the
// COM plugin ABI; it is only ever parsed by this translation unit.
struct PluginConfig {
    bool enabled    = true;   // when false, OnTick is a no-op
    bool clearOnStop = true;  // when false, OnStop leaves the context intact
};

} // namespace ZHLN::Animation

namespace {

using namespace ZHLN;

class AnimationPlugin final : public COM::Implements<AnimationPlugin, IPlugin, IPluginTick> {
  public:
    explicit AnimationPlugin(Animation::PluginConfig config) noexcept
        : _config(std::move(config)) {}

    auto OnStart(ICapabilityHost*) noexcept -> COM::Result<void> override {
        // Animation::Layer is default-constructed and starts lazily on first
        // tick; there is no engine state to acquire here.
        return COM::Success;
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
        if (host == nullptr) {
            return;
        }
        if (_config.clearOnStop) {
            if (IEngine* engine = host->Borrow<IEngine>()) _layer.Stop(*engine);
        }
    }

  private:
    Animation::Layer        _layer {};
    Animation::PluginConfig _config {};
};

} // namespace

namespace ZHLN::COM {

ZHLN_EXPORT auto CreatePlugin(const ChainInNode* config, ILogger* logger) noexcept -> Result<IPlugin*> {
    Animation::PluginConfig parsed {};
    const auto              checked = DispatchInChain<Animation::PluginConfig>(
        config,
        [&](const Animation::PluginConfig& value) noexcept {
            parsed = value;
        });
    if (!checked.HasValue()) {
        ReportPluginConfigError(logger, "animation", checked.Error());
        return checked.Error();
    }
    auto* instance = new (std::nothrow) AnimationPlugin(parsed);
    if (instance == nullptr) {
        return Error::AllocationFailed;
    }
    return static_cast<IPlugin*>(instance);
}

} // namespace ZHLN::COM

template <>
ZHLN_EXPORT void ZHLN::COM::EntryPointWitness<&ZHLN::COM::CreatePlugin>::Seal() noexcept {}
