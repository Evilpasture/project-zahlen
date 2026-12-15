// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <FreeCam/FreeCam.hpp>
#include <Zahlen/COM/IActionContext.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/ISystemScheduler.hpp>
#include <Zahlen/Common.h>
#include <Zahlen/COM/IPlugin.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <new>
#include <type_traits>

namespace {

using namespace ZHLN;

class FreeCamPlugin final : public COM::Implements<FreeCamPlugin, IAppLayer> {
  public:
    constexpr FreeCamPlugin(FreeCam::Component config, bool customConfig) noexcept
        : _config(config), _customConfig(customConfig) {}

    auto OnStart(IEngine* engine) noexcept -> COM::Result<void> override {
        if (engine == nullptr) {
            return COM::Error::NullArgument;
        }
        if (auto* actions = engine->Actions(); actions != nullptr && !actions->HasActionMap(FreeCam::Input::kActionMap)) {
            actions->ConfigureMap<FreeCam::Input>();
        }
        if (_customConfig) {
            if (auto* entities = engine->Entities()) {
                _appliedCustom = FreeCam::Attach(*entities, _config);
            }
        }
        if (auto* entities = engine->Entities()) FreeCam::Seed(*entities);
        ISystemScheduler* scheduler = engine->Scheduler();
        if (scheduler == nullptr) return COM::Error::InvalidArgument;
        auto registered = AddSystem<&FreeCam::UpdateSystem>(
            *scheduler, System::Stage::Render, System::Placement::Before, "CameraSystem");
        if (!registered.has_value()) return COM::Error::InvalidArgument;
        _system = std::move(registered.value());
        return COM::Success;
    }

    auto OnTick(IEngine*, float) noexcept -> COM::Result<void> override {
        return COM::Success;
    }

    auto OnBeforeRender(IEngine* engine, float dt) noexcept -> COM::Result<void> override {
        if (engine == nullptr) {
            return COM::Error::NullArgument;
        }
        if (_customConfig && !_appliedCustom) {
            if (auto* entities = engine->Entities()) {
                _appliedCustom = FreeCam::Attach(*entities, _config);
            }
        }
        if (auto* entities = engine->Entities()) FreeCam::Seed(*entities);
        (void)dt;
        return COM::Success;
    }

    auto OnAfterTick(IEngine*, float) noexcept -> COM::Result<void> override {
        return COM::Success;
    }

    void OnStop(IEngine* engine) noexcept override {
        _system.Reset(); // Unregister while the plugin's callback code is still mapped.
        if (engine != nullptr) {
            if (auto* entities = engine->Entities()) {
                FreeCam::Detach(*entities);
            }
        }
    }

  private:
    FreeCam::Component _config {};
    bool               _customConfig  = false;
    bool               _appliedCustom = false;
    ScopedSystem       _system {};
};

} // namespace

namespace ZHLN::COM {

ZHLN_EXPORT auto CreateAppLayerRaw(const ChainInNode* config) noexcept -> Result<IAppLayer*> {
    FreeCam::Component knobs {};
    bool               hasKnobs = false;
    const auto         checked  = DispatchInChain<FreeCam::Component>(
        config,
        [&](const FreeCam::Component& value) noexcept {
            knobs    = value;
            hasKnobs = true;
        });
    if (!checked.HasValue()) {
        return checked.Error();
    }
    auto* instance = new (std::nothrow) FreeCamPlugin(knobs, hasKnobs);
    if (instance == nullptr) {
        return Error::AllocationFailed;
    }
    return static_cast<IAppLayer*>(instance);
}

} // namespace ZHLN::COM

template <>
ZHLN_EXPORT void ZHLN::COM::EntryPointWitness<&ZHLN::COM::CreateAppLayerRaw>::Seal() noexcept {}
