// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <Terrain/Terrain.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IPlugin.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/Common.h>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <new>

namespace {

using namespace ZHLN;

class TerrainPlugin final : public COM::Implements<TerrainPlugin, IAppLayer> {
  public:
    constexpr TerrainPlugin(Terrain::TileConfig config, bool spawnInitialTile) noexcept
        : _config(config), _spawnInitialTile(spawnInitialTile) {}

    auto OnStart(IEngine* engine) noexcept -> COM::Result<void> override {
        if (engine == nullptr) return COM::Error::NullArgument;
        if (!_spawnInitialTile) return COM::Success;
        auto* services = engine->Services();
        if (services == nullptr) return COM::Error::InvalidArgument;
        auto cache = services->Query<ISceneResourceCache>();
        if (!cache) return COM::Error::InvalidArgument;
        const auto spawned = Terrain::SpawnTerrainTile(*engine, *cache, _config);
        if (!spawned.HasValue()) return spawned.Error();
        _tileEntity = spawned.Value();
        return COM::Success;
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
        if (_tileEntity != Entity {} && engine != nullptr) {
            if (auto* entities = engine->Entities()) {
                entities->Despawn(_tileEntity);
            }
        }
        _tileEntity = Entity {};
    }

  private:
    Terrain::TileConfig _config {};
    bool                _spawnInitialTile = false;
    Entity              _tileEntity {};
};

} // namespace

namespace ZHLN::COM {

ZHLN_EXPORT auto CreateAppLayerRaw(const ChainInNode* config) noexcept -> Result<IAppLayer*> {
    Terrain::TileConfig tileConfig {};
    bool                hasConfig = false;
    const auto          checked   = DispatchInChain<Terrain::TileConfig>(
        config,
        [&](const Terrain::TileConfig& value) noexcept {
            tileConfig = value;
            hasConfig  = true;
        }
    );
    if (!checked.HasValue()) return checked.Error();
    auto* instance = new (std::nothrow) TerrainPlugin(tileConfig, hasConfig);
    if (instance == nullptr) return Error::AllocationFailed;
    return static_cast<IAppLayer*>(instance);
}

} // namespace ZHLN::COM

template <>
ZHLN_EXPORT void ZHLN::COM::EntryPointWitness<&ZHLN::COM::CreateAppLayerRaw>::Seal() noexcept {}
