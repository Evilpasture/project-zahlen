// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "AssetLibrary.hpp"
#include "EnvironmentSync.hpp"
#include "SceneResourceCache.hpp"
#include "TextureCache.hpp"

#include <Services/ScopedService.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IPlugin.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/ITextureCache.hpp>
#include <Zahlen/COM/LoggerView.hpp>
#include <Zahlen/Common.h>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/Reflection/EnumFormat.hpp>
#include <new>
#include <string_view>

namespace {

using namespace ZHLN;

inline constexpr std::string_view kPluginLog {"Assets"};

class AssetsPlugin final: public COM::Implements<AssetsPlugin, COM::IAppLayer> {
  public:
    AssetsPlugin() noexcept = default;

    auto OnStart(COM::IEngine* engine) noexcept -> COM::Result<void> override {
        if (engine == nullptr || engine->Services() == nullptr) {
            return COM::Error::NullArgument;
        }

        // Reuse an already-published library/cache if the host called Ensure* first;
        // otherwise create and own both services for the lifetime of this plugin.
        if (!engine->Services()->Query<COM::IAssetLibrary>()) {
            auto library = Assets::CreateAssetLibrary(*engine);
            if (!library) {
                return COM::Error::AllocationFailed;
            }
            const auto reg = _libraryRegistration.Register<COM::IAssetLibrary>(*engine->Services(), library.Get());
            if (!reg.HasValue()) {
                COM::LoggerView {engine->Logger(), kPluginLog}.Error(
                    "Failed to register COM::IAssetLibrary service: {}", COM::FormatError(reg.Error())
                );
                return COM::Error::SubsystemFailure;
            }
            _library = std::move(library);
        }

        if (!engine->Services()->Query<COM::ISceneResourceCache>()) {
            auto cache = Assets::CreateSceneResourceCache(*engine);
            if (!cache) {
                _libraryRegistration.Reset();
                if (_library) {
                    _library->ClearCache();
                    _library = {};
                }
                return COM::Error::AllocationFailed;
            }
            const auto reg = _cacheRegistration.Register<COM::ISceneResourceCache>(*engine->Services(), cache.Get());
            if (!reg.HasValue()) {
                COM::LoggerView {engine->Logger(), kPluginLog}.Error(
                    "Failed to register COM::ISceneResourceCache service: {}", COM::FormatError(reg.Error())
                );
                cache->ClearCache();
                _libraryRegistration.Reset();
                if (_library) {
                    _library->ClearCache();
                    _library = {};
                }
                return COM::Error::SubsystemFailure;
            }
            _cache = std::move(cache);
        }

        if (!engine->Services()->Query<COM::ITextureCache>()) {
            auto textures = Assets::CreateTextureCache(*engine);
            if (!textures) {
                OnStop(engine);
                return COM::Error::AllocationFailed;
            }
            const auto reg = _textureRegistration.Register<COM::ITextureCache>(*engine->Services(), textures.Get());
            if (!reg.HasValue()) {
                COM::LoggerView {engine->Logger(), kPluginLog}.Error(
                    "Failed to register COM::ITextureCache service: {}", COM::FormatError(reg.Error())
                );
                textures->ClearCache();
                OnStop(engine);
                return COM::Error::SubsystemFailure;
            }
            _textures = std::move(textures);
        }

        return COM::Success;
    }

    auto OnTick(COM::IEngine*, float) noexcept -> COM::Result<void> override {
        return COM::Success;
    }

    auto OnBeforeRender(COM::IEngine* engine, float) noexcept -> COM::Result<void> override {
        if (engine == nullptr) {
            return COM::Success;
        }
        if (const auto textures = _textures ? _textures : engine->Services()->Query<COM::ITextureCache>()) {
            textures->SyncDevice();
        }
        if (const auto cache = _cache ? _cache : engine->Services()->Query<COM::ISceneResourceCache>()) {
            const auto syncedCache = cache->SyncDevice();
            if (!syncedCache.HasValue()) {
                COM::LoggerView {engine->Logger(), kPluginLog}.Warn(
                    "Scene resource cache device sync failed: {}", COM::FormatError(syncedCache.Error())
                );
            }
        }
        if (const auto library = _library ? _library : engine->Services()->Query<COM::IAssetLibrary>()) {
            const auto synced = Assets::SyncEnvironment(*engine, *library);
            if (!synced.HasValue()) {
                COM::LoggerView {engine->Logger(), kPluginLog}.Warn(
                    "Environment synchronization failed: {}", COM::FormatError(synced.Error())
                );
            }
        }
        return COM::Success;
    }

    auto OnAfterTick(COM::IEngine*, float) noexcept -> COM::Result<void> override {
        return COM::Success;
    }

    void OnStop(COM::IEngine*) noexcept override {
        _textureRegistration.Reset();
        if (_textures) {
            _textures->ClearCache();
            _textures = {};
        }
        _cacheRegistration.Reset();
        if (_cache) {
            _cache->ClearCache();
            _cache = {};
        }
        _libraryRegistration.Reset();
        if (_library) {
            _library->ClearCache();
            _library = {};
        }
    }

  private:
    COM::Ref<COM::IAssetLibrary>       _library {};
    ScopedService                      _libraryRegistration {};
    COM::Ref<COM::ISceneResourceCache> _cache {};
    ScopedService                      _cacheRegistration {};
    COM::Ref<COM::ITextureCache>       _textures {};
    ScopedService                      _textureRegistration {};
};

} // namespace

namespace ZHLN::COM {

ZHLN_EXPORT auto CreateAppLayerRaw(const ChainInNode* config) noexcept -> Result<IAppLayer*> {
    if (config != nullptr) {
        return config->data == nullptr ? Error::NullArgument : Error::UnsupportedExtension;
    }
    auto* instance = new (std::nothrow) AssetsPlugin();
    if (instance == nullptr) {
        return Error::AllocationFailed;
    }
    return static_cast<IAppLayer*>(instance);
}

} // namespace ZHLN::COM

template <>
ZHLN_EXPORT void ZHLN::COM::EntryPointWitness<&ZHLN::COM::CreateAppLayerRaw>::Seal() noexcept {}
