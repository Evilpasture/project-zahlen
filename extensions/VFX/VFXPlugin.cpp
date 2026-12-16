// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <VFX/CombatFX.hpp>
#include <VFX/Explosion.hpp>
#include <VFX/Lightning.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IPlugin.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/ITextureCache.hpp>
#include <Zahlen/Common.h>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <new>

namespace {

using namespace ZHLN;

class VFXPlugin final : public COM::Implements<VFXPlugin, IAppLayer> {
  public:
    auto OnStart(IEngine* engine) noexcept -> COM::Result<void> override {
        if (engine == nullptr) return COM::Error::NullArgument;
        if (auto* services = engine->Services()) {
            if (auto textures = services->Query<ITextureCache>()) {
                const auto explosion = VFX::AcquireExplosionTextures(*textures);
                if (!explosion.HasValue()) return explosion.Error();
                const auto impact = VFX::AcquireImpactTextures(*textures);
                if (!impact.HasValue()) {
                    VFX::ReleaseExplosionTextures(*textures, explosion.Value());
                    return impact.Error();
                }
                _explosionTextures = explosion.Value();
                _impactTextures    = impact.Value();
            }
        }
        return COM::Success;
    }

    auto OnTick(IEngine*, float) noexcept -> COM::Result<void> override {
        return COM::Success;
    }

    auto OnBeforeRender(IEngine* engine, float dt) noexcept -> COM::Result<void> override {
        if (engine == nullptr) return COM::Error::NullArgument;
        VFX::StepLightning(*engine, FrameDt {dt});
        return COM::Success;
    }

    auto OnAfterTick(IEngine*, float) noexcept -> COM::Result<void> override {
        return COM::Success;
    }

    void OnStop(IEngine* engine) noexcept override {
        if (engine != nullptr) {
            if (auto* services = engine->Services()) {
                if (auto textures = services->Query<ITextureCache>()) {
                    VFX::ReleaseImpactTextures(*textures, _impactTextures);
                    VFX::ReleaseExplosionTextures(*textures, _explosionTextures);
                }
            }
        }
        _impactTextures    = {};
        _explosionTextures = {};
    }

  private:
    VFX::ExplosionTextures _explosionTextures {};
    VFX::ImpactTextures    _impactTextures {};
};

} // namespace

namespace ZHLN::COM {

ZHLN_EXPORT auto CreateAppLayerRaw(const ChainInNode* config) noexcept -> Result<IAppLayer*> {
    if (config != nullptr) return Error::InvalidArgument;
    auto* instance = new (std::nothrow) VFXPlugin();
    if (instance == nullptr) return Error::AllocationFailed;
    return static_cast<IAppLayer*>(instance);
}

} // namespace ZHLN::COM

template <>
ZHLN_EXPORT void ZHLN::COM::EntryPointWitness<&ZHLN::COM::CreateAppLayerRaw>::Seal() noexcept {}
