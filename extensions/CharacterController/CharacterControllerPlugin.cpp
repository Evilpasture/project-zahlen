// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Dynamically loadable COM::IAppLayer for the CharacterController extension.
// Registers the typed PrePhysics systems through the standard plugin ABI.
// Configuration arrives through a ChainInNode payload (PluginConfig); an
// absent or empty chain means default configuration.

#include <CharacterController/CharacterController.hpp>

#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IPlugin.hpp>
#include <Zahlen/Common.h>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <new>
#include <type_traits>
#include <utility>

namespace ZHLN::Character {

struct PluginConfig {
    bool enabled      = true;
    bool detachOnStop = true;
};

static_assert(std::is_standard_layout_v<PluginConfig> && std::is_trivially_copyable_v<PluginConfig>);

} // namespace ZHLN::Character

namespace {

using namespace ZHLN;

class CharacterControllerPlugin final : public COM::Implements<CharacterControllerPlugin, IAppLayer> {
  public:
    explicit CharacterControllerPlugin(Character::PluginConfig config) noexcept
        : _config(std::move(config)) {}

    auto OnStart(IEngine* engine) noexcept -> COM::Result<void> override {
        if (engine == nullptr) {
            return COM::Error::NullArgument;
        }
        if (!_config.enabled) {
            return COM::Success;
        }
        const auto started = _layer.Start(*engine);
        _started = started.HasValue();
        return started;
    }

    auto OnTick(IEngine*, float) noexcept -> COM::Result<void> override {
        return COM::Success;
    }

    auto OnBeforeRender(IEngine*, float) noexcept -> COM::Result<void> override {
        return COM::Success;
    }

    auto OnAfterTick(IEngine*, float) noexcept -> COM::Result<void> override {
        return COM::Success;
    }

    void OnStop(IEngine* engine) noexcept override {
        _layer.Stop(engine, _started && _config.detachOnStop);
        _started = false;
    }

  private:
    Character::Layer        _layer {};
    Character::PluginConfig _config {};
    bool                    _started = false;
};

} // namespace

namespace ZHLN::COM {

ZHLN_EXPORT auto CreateAppLayerRaw(const ChainInNode* config) noexcept -> Result<IAppLayer*> {
    ZHLN::Character::PluginConfig parsed {};
    const auto checked = DispatchInChain<ZHLN::Character::PluginConfig>(
        config,
        [&](const ZHLN::Character::PluginConfig& value) noexcept {
            parsed = value;
        });
    if (!checked.HasValue()) {
        return checked.Error();
    }
    auto* instance = new (std::nothrow) CharacterControllerPlugin(parsed);
    if (instance == nullptr) {
        return Error::AllocationFailed;
    }
    return static_cast<IAppLayer*>(instance);
}

} // namespace ZHLN::COM

template <>
ZHLN_EXPORT void ZHLN::COM::EntryPointWitness<&ZHLN::COM::CreateAppLayerRaw>::Seal() noexcept {}
