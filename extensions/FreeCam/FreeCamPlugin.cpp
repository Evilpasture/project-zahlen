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

class FreeCamPlugin final : public COM::Implements<FreeCamPlugin, IPlugin, IPluginBeforeRender> {
  public:
    constexpr FreeCamPlugin(FreeCam::Component config, bool customConfig) noexcept
        : _config(config), _customConfig(customConfig) {}

    auto OnStart(ICapabilityHost* host) noexcept -> COM::Result<void> override {
        if (host == nullptr) {
            return COM::Error::NullArgument;
        }
        if (auto* actions = host->Borrow<IActionContext>(); actions != nullptr && !actions->HasActionMap(FreeCam::Input::kActionMap)) {
            actions->ConfigureMap<FreeCam::Input>();
        }
        if (_customConfig) {
            if (auto* entities = host->Borrow<IEntities>()) {
                _appliedCustom = FreeCam::Attach(*entities, _config);
            }
        }
        if (auto* entities = host->Borrow<IEntities>()) FreeCam::Seed(*entities);
        ISystemScheduler* scheduler = host->Borrow<ISystemScheduler>();
        if (scheduler == nullptr) return COM::Error::InvalidArgument;
        auto registered = AddSystem<&FreeCam::UpdateSystem>(
            *scheduler, System::Stage::Render, System::Placement::Before, "CameraSystem", this);
        if (!registered.has_value()) return COM::Error::InvalidArgument;
        return COM::Success;
    }


    auto OnBeforeRender(ICapabilityHost* host, float dt) noexcept -> COM::Result<void> override {
        if (host == nullptr) {
            return COM::Error::NullArgument;
        }
        if (_customConfig && !_appliedCustom) {
            if (auto* entities = host->Borrow<IEntities>()) {
                _appliedCustom = FreeCam::Attach(*entities, _config);
            }
        }
        if (auto* entities = host->Borrow<IEntities>()) FreeCam::Seed(*entities);
        (void)dt;
        return COM::Success;
    }


    void OnStop(ICapabilityHost* host) noexcept override {
        if (host != nullptr) {
            if (auto* scheduler = host->Borrow<ISystemScheduler>()) scheduler->UnregisterOwner(this);
            if (auto* entities = host->Borrow<IEntities>()) FreeCam::Detach(*entities);
        }
    }

  private:
    FreeCam::Component _config {};
    bool               _customConfig  = false;
    bool               _appliedCustom = false;
};

} // namespace

namespace ZHLN::COM {

ZHLN_EXPORT auto CreatePlugin(const ChainInNode* config, ILogger* logger) noexcept -> Result<IPlugin*> {
    FreeCam::Component knobs {};
    bool               hasKnobs = false;
    const auto         checked  = DispatchInChain<FreeCam::Component>(
        config,
        [&](const FreeCam::Component& value) noexcept {
            knobs    = value;
            hasKnobs = true;
        });
    if (!checked.HasValue()) {
        ReportPluginConfigError(logger, "freecam", checked.Error());
        return checked.Error();
    }
    auto* instance = new (std::nothrow) FreeCamPlugin(knobs, hasKnobs);
    if (instance == nullptr) {
        return Error::AllocationFailed;
    }
    return static_cast<IPlugin*>(instance);
}

} // namespace ZHLN::COM

template <>
ZHLN_EXPORT void ZHLN::COM::EntryPointWitness<&ZHLN::COM::CreatePlugin>::Seal() noexcept {}
