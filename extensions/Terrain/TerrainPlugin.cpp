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

class TerrainPlugin final : public COM::Implements<TerrainPlugin, IPlugin> {
  public:
    constexpr TerrainPlugin(Terrain::TileConfig config, bool spawnInitialTile) noexcept
        : _config(config), _spawnInitialTile(spawnInitialTile) {}

    auto OnStart(ICapabilityHost* host) noexcept -> COM::Result<void> override {
        if (host == nullptr) return COM::Error::NullArgument;
        if (!_spawnInitialTile) return COM::Success;
        auto* services = host->Borrow<IServiceRegistry>();
        if (services == nullptr) return COM::Error::InvalidArgument;
        auto cache = services->Query<ISceneResourceCache>();
        if (!cache) return COM::Error::InvalidArgument;
        IEngine* engine = host->Borrow<IEngine>();
        if (engine == nullptr) {
            return COM::Error::UnsupportedExtension;
        }
        const auto spawned = Terrain::SpawnTerrainTile(*engine, *cache, _config);
        if (!spawned.HasValue()) return spawned.Error();
        _tileEntity = spawned.Value();
        return COM::Success;
    }




    void OnStop(ICapabilityHost* host) noexcept override {
        IEngine* engine = host != nullptr ? host->Borrow<IEngine>() : nullptr;
        if (_tileEntity != Entity {} && engine != nullptr) {
            if (auto* entities = host->Borrow<IEntities>()) {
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

ZHLN_EXPORT auto CreatePlugin(const ChainInNode* config, ILogger* logger) noexcept -> Result<IPlugin*> {
    Terrain::TileConfig tileConfig {};
    bool                hasConfig = false;
    const auto          checked   = DispatchInChain<Terrain::TileConfig>(
        config,
        [&](const Terrain::TileConfig& value) noexcept {
            tileConfig = value;
            hasConfig  = true;
        }
    );
    if (!checked.HasValue()) {
        ReportPluginConfigError(logger, "terrain", checked.Error());
        return checked.Error();
    }
    auto* instance = new (std::nothrow) TerrainPlugin(tileConfig, hasConfig);
    if (instance == nullptr) return Error::AllocationFailed;
    return static_cast<IPlugin*>(instance);
}

} // namespace ZHLN::COM

template <>
ZHLN_EXPORT void ZHLN::COM::EntryPointWitness<&ZHLN::COM::CreatePlugin>::Seal() noexcept {}
