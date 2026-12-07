// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Dynamically loadable COM::IAppLayer + Scene::ISceneService plugin. Exposes
// reflection-driven TOML scene validation, instantiation, and extraction across
// the standard COM plugin ABI without requiring hosts to link zahlen_scene or
// zahlen_serialization.
//
// Strictly VFS/bytes-only: opens virtual paths through COM::IAssetFileProvider
// published on IEngine::Services(), never touches the host OS filesystem.

#include <Toolkit/Graphics/ResourceScope.hpp>
#include <Scene/ISceneService.hpp>
#include <Scene/Scene.hpp>
#include <Toolkit/Services/ScopedService.hpp>
#include <toml/SceneTOML.hpp>
#include <toml/TOML.hpp>

#include <Zahlen/COM/IAssetFileProvider.hpp>
#include <Zahlen/COM/IAssetImporters.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IPlugin.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/LoggerView.hpp>
#include <Zahlen/Common.h>
#include <Zahlen/Core/COM/ArrayView.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/Reflection/EnumFormat.hpp>
#include <cstdint>
#include <new>
#include <string>
#include <string_view>

namespace {

using namespace ZHLN;

inline constexpr std::string_view kPluginLog {"Scene"};

[[nodiscard]] constexpr auto ToPluginError(Scene::SceneError error) noexcept -> Scene::PluginError {
    switch (error) {
        case Scene::SceneError::MaterialCreationFailed: return Scene::PluginError::MaterialCreationFailed;
        case Scene::SceneError::PrefabNotFound:         return Scene::PluginError::PrefabNotFound;
        case Scene::SceneError::UnknownLightType:       return Scene::PluginError::UnknownLightType;
        case Scene::SceneError::EntityCreationFailed:   return Scene::PluginError::EntityCreationFailed;
        case Scene::SceneError::PhysicsCreationFailed:  return Scene::PluginError::PhysicsCreationFailed;
        case Scene::SceneError::InvalidEntity:          return Scene::PluginError::InvalidEntity;
    }
    return Scene::PluginError::InvalidEntity;
}

class ScenePlugin final : public COM::Implements<ScenePlugin, IAppLayer, Scene::ISceneService> {
  public:
    ScenePlugin() noexcept = default;

    // --- COM::IAppLayer ------------------------------------------------------

    auto OnStart(IEngine* engine) noexcept -> COM::Result<void> override {
        if (engine == nullptr) {
            return COM::Error::NullArgument;
        }
        _engine = engine;
        if (IServiceRegistry* services = engine->Services(); services != nullptr) {
            if (!services->Query<Scene::ISceneService>()) {
                const auto reg = _serviceRegistration.Register<Scene::ISceneService>(
                    *services, static_cast<Scene::ISceneService*>(this)
                );
                if (!reg.HasValue()) {
                    _engine = nullptr;
                    LoggerView {engine->Logger(), kPluginLog}.Error(
                        "Failed to register Scene::ISceneService: {}", COM::FormatError(reg.Error())
                    );
                    return COM::Error::SubsystemFailure;
                }
            }
        }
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

    void OnStop(IEngine*) noexcept override {
        _fallbackScopes.clear();
        _serviceRegistration.Reset();
        _engine = nullptr;
    }

    // --- Scene::ISceneService ------------------------------------------------

    auto ValidateTOML(COM::StringView tomlText) const noexcept -> COM::Result<void, Scene::PluginError> override {
        if (_engine == nullptr) {
            return Scene::PluginError::NotStarted;
        }
        if (tomlText.size > 0 && tomlText.data == nullptr) {
            return Scene::PluginError::NullArgument;
        }
        const std::string_view text = tomlText.size > 0 ? std::string_view(tomlText.data, tomlText.size) : std::string_view {};
        const auto             parsed = ReflectTOML::ParseWithDiagnostics<Scene::Document>(text);
        if (!parsed) {
            return Scene::PluginError::ParseFailed;
        }
        const auto assets = _engine->Services() != nullptr
                                ? _engine->Services()->Query<IAssetLibrary>()
                                : COM::Ref<IAssetLibrary> {};
        if (const auto valid = Scene::Validate(assets.Get(), *parsed); !valid) {
            return ToPluginError(valid.error());
        }
        return COM::Success;
    }

    auto InstantiateTOML(COM::StringView tomlText, Scene::LoadOptions options) noexcept
        -> COM::Result<Scene::InstantiateSummary, Scene::PluginError> override {
        if (_engine == nullptr) {
            return Scene::PluginError::NotStarted;
        }
        if (tomlText.size > 0 && tomlText.data == nullptr) {
            return Scene::PluginError::NullArgument;
        }
        const std::string_view text = tomlText.size > 0 ? std::string_view(tomlText.data, tomlText.size) : std::string_view {};
        const auto             parsed = ReflectTOML::ParseWithDiagnostics<Scene::Document>(text);
        if (!parsed) {
            return Scene::PluginError::ParseFailed;
        }
        if (options.clearBeforeLoad) {
            _fallbackScopes.clear();
            _engine->ClearScene();
        }
        const auto importers = _engine->Services() != nullptr
                                   ? _engine->Services()->Query<IAssetImporters>()
                                   : COM::Ref<IAssetImporters> {};
        auto built = Scene::Instantiate(
            *_engine, *parsed, importers.Get(), Scene::InstantiateOptions {.buildBLAS = options.buildBLAS}
        );
        if (!built) {
            return ToPluginError(built.error());
        }
        if (!built->fallbackResources.Empty()) {
            _fallbackScopes.push_back(std::move(built->fallbackResources));
        }
        return Scene::InstantiateSummary {
            .entityCount = static_cast<uint32_t>(built->entities.size()),
            .lightCount  = static_cast<uint32_t>(built->lights.size()),
        };
    }

    auto LoadVirtualTOML(COM::StringView virtualPath, Scene::LoadOptions options) noexcept
        -> COM::Result<Scene::InstantiateSummary, Scene::PluginError> override {
        if (_engine == nullptr) {
            return Scene::PluginError::NotStarted;
        }
        if (virtualPath.data == nullptr) {
            return Scene::PluginError::NullArgument;
        }
        if (virtualPath.size == 0) {
            return Scene::PluginError::InvalidArgument;
        }
        const auto files = _engine->Services() != nullptr
                               ? _engine->Services()->Query<IAssetFileProvider>()
                               : COM::Ref<IAssetFileProvider> {};
        if (!files) {
            return Scene::PluginError::FileProviderUnavailable;
        }
        const auto opened = files->OpenVirtualFile(virtualPath);
        if (!opened) {
            return Scene::PluginError::FileReadFailed;
        }
        const std::string_view text = (*opened)->Text();
        return InstantiateTOML(COM::StringView(text), options);
    }

    auto SerializeTOML() const noexcept -> COM::Result<COM::IArrayView<char>*, Scene::PluginError> override {
        if (_engine == nullptr) {
            return Scene::PluginError::NotStarted;
        }
        const Scene::Document snapshot   = Scene::Extract(*_engine);
        const std::string     serialized = ReflectTOML::Serialize(snapshot);
        auto* const view = COM::MakeCharArrayView(serialized);
        if (view == nullptr) {
            return Scene::PluginError::AllocationFailed;
        }
        return view;
    }

  private:
    IEngine*                   _engine = nullptr;
    ScopedService              _serviceRegistration {};
    std::vector<ResourceScope> _fallbackScopes {};
};

} // namespace

namespace ZHLN::COM {

ZHLN_EXPORT auto CreateAppLayerRaw(const ChainInNode* config) noexcept -> Result<IAppLayer*> {
    if (config != nullptr) {
        return config->data == nullptr ? Error::NullArgument : Error::UnsupportedExtension;
    }
    auto* instance = new (std::nothrow) ScenePlugin();
    if (instance == nullptr) {
        return Error::AllocationFailed;
    }
    return static_cast<IAppLayer*>(instance);
}

} // namespace ZHLN::COM

template <>
ZHLN_EXPORT void ZHLN::COM::EntryPointWitness<&ZHLN::COM::CreateAppLayerRaw>::Seal() noexcept {}
