// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Dynamically loadable COM::IPlugin + Scene::ISceneService plugin. Exposes
// reflection-driven TOML scene validation, instantiation, and extraction across
// the standard COM plugin ABI without requiring hosts to link zahlen_scene or
// zahlen_serialization.
//
// Strictly VFS/bytes-only: opens virtual paths through COM::IAssetFileProvider
// published on IEngine::Services(), never touches the host OS filesystem.

#include <Scene/ISceneService.hpp>
#include <Scene/Scene.hpp>
#include <TOML/Scene.hpp>
#include <TOML/TOML.hpp>

#include <Zahlen/COM/IAssetFileProvider.hpp>
#include <Zahlen/COM/IAssetImporters.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IPlugin.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/ILogger.hpp>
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

class ScenePlugin final : public COM::Implements<ScenePlugin, IPlugin, Scene::ISceneService> {
  public:
    ScenePlugin() noexcept = default;

    // --- COM::IPlugin ------------------------------------------------------

    auto OnStart(ICapabilityHost* host) noexcept -> COM::Result<void> override {
        if (host == nullptr) {
            return COM::Error::NullArgument;
        }
        // A service interface has no host parameter, so this plugin remembers
        // the host it was started in and borrows from it for the rest of its
        // life. Scene instantiation and extraction are engine operations, so a
        // host that is not a full engine is refused here rather than answered
        // with a service whose every method would return NotStarted.
        _host   = host;
        _engine = host->Borrow<IEngine>();
        if (_engine == nullptr) {
            return COM::Error::UnsupportedExtension;
        }
        if (IServiceRegistry* services = host->Borrow<IServiceRegistry>(); services != nullptr) {
            if (!services->Query<Scene::ISceneService>()) {
                const auto reg = services->Register<Scene::ISceneService>(static_cast<Scene::ISceneService*>(this), this);
                if (!reg.HasValue()) {
                    _engine = nullptr;
                    ILogger::Error(host->Borrow<ILogger>(), WireLogChannel {kPluginLog},
                        "Failed to register Scene::ISceneService: {}", COM::FormatError(reg.Error())
                    );
                    return COM::Error::SubsystemFailure;
                }
            }
        }
        return COM::Success;
    }




    void OnStop(ICapabilityHost* host) noexcept override {
        if (auto* services = host != nullptr ? host->Borrow<IServiceRegistry>() : nullptr) {
            services->UnregisterOwner(this);
        }
        _engine = nullptr;
        _host   = nullptr;
    }

    // --- Scene::ISceneService ------------------------------------------------

    auto ValidateTOML(COM::StringView tomlText) const noexcept -> COM::Result<void, Scene::PluginError> override {
        if (_engine == nullptr) {
            return Scene::PluginError::NotStarted;
        }
        if (tomlText.size() > 0 && tomlText.data() == nullptr) {
            return Scene::PluginError::NullArgument;
        }
        const std::string_view text = tomlText.size() > 0 ? std::string_view(tomlText.data(), tomlText.size()) : std::string_view {};
        const auto             parsed = ReflectTOML::ParseWithDiagnostics<Scene::Document>(text);
        if (!parsed) {
            return Scene::PluginError::ParseFailed;
        }
        const auto assets = _host->Borrow<IServiceRegistry>() != nullptr
                                ? _host->Borrow<IServiceRegistry>()->Query<IAssetLibrary>()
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
        if (tomlText.size() > 0 && tomlText.data() == nullptr) {
            return Scene::PluginError::NullArgument;
        }
        const std::string_view text = tomlText.size() > 0 ? std::string_view(tomlText.data(), tomlText.size()) : std::string_view {};
        const auto             parsed = ReflectTOML::ParseWithDiagnostics<Scene::Document>(text);
        if (!parsed) {
            return Scene::PluginError::ParseFailed;
        }
        if (options.clearBeforeLoad) {
            _engine->ClearScene();
        }
        const auto importers = _host->Borrow<IServiceRegistry>() != nullptr
                                   ? _host->Borrow<IServiceRegistry>()->Query<IAssetImporters>()
                                   : COM::Ref<IAssetImporters> {};
        auto built = Scene::Instantiate(
            *_engine, *parsed, importers.Get(), Scene::InstantiateOptions {.buildBLAS = options.buildBLAS}
        );
        if (!built) {
            return ToPluginError(built.error());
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
        if (virtualPath.data() == nullptr) {
            return Scene::PluginError::NullArgument;
        }
        if (virtualPath.size() == 0) {
            return Scene::PluginError::InvalidArgument;
        }
        const auto files = _host->Borrow<IServiceRegistry>() != nullptr
                               ? _host->Borrow<IServiceRegistry>()->Query<IAssetFileProvider>()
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
    // Borrowed, never released. Valid from a successful OnStart until OnStop.
    ICapabilityHost* _host   = nullptr;
    IEngine*         _engine = nullptr;
};

} // namespace

namespace ZHLN::COM {

ZHLN_EXPORT auto CreatePlugin(const ChainInNode* config, ILogger* logger) noexcept -> Result<IPlugin*> {
    if (config != nullptr) {
        const Error refused = config->data == nullptr ? Error::NullArgument : Error::UnsupportedExtension;
        ReportPluginConfigError(logger, "scene", refused);
        return refused;
    }
    auto* instance = new (std::nothrow) ScenePlugin();
    if (instance == nullptr) {
        return Error::AllocationFailed;
    }
    return static_cast<IPlugin*>(instance);
}

} // namespace ZHLN::COM

template <>
ZHLN_EXPORT void ZHLN::COM::EntryPointWitness<&ZHLN::COM::CreatePlugin>::Seal() noexcept {}
