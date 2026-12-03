// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Dynamically loadable COM::IAppLayer + COM::IAssetImporter plugin for glTF 2.0
// (.gltf / .glb). Isolates cgltf, stb_image (zahlen_image), and simdjson
// (zahlen_serialization) behind the COM plugin boundary so hosts can import
// glTF assets without linking third-party format libraries.

#include <glTF/GLTFAssets.hpp>

#include <Zahlen/COM/IAssetImporter.hpp>
#include <Zahlen/COM/IAssetImporters.hpp>
#include <Zahlen/COM/PluginServices.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IPlugin.hpp>
#include <Zahlen/Common.h>
#include <Zahlen/Log.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <algorithm>
#include <new>
#include <span>
#include <string_view>
#include <type_traits>
#include <vector>

namespace {

using namespace ZHLN;

// This plugin answers in its own vocabulary; the protocol's SubsystemFailure
// promises that the reason is in the log, so the typed code is written here
// while it is still typed. `what` names the call that refused.
template <typename E>
    requires std::is_enum_v<E>
auto Refuse(E cause) noexcept -> COM::Error {
    ZHLN::Log<ZHLN::LogSeverity::Error>(ZHLN::LogChannel {"glTF"}, "{}", COM::FormatError(cause));
    return COM::Error::SubsystemFailure;
}


class GLTFPlugin final : public COM::Implements<GLTFPlugin, COM::IAppLayer, COM::IAssetImporter> {
  public:
    explicit GLTFPlugin(COM::PluginServices services) noexcept: _services(services) {
    }

    // --- COM::IAppLayer ------------------------------------------------------

    auto OnStart(COM::IEngine* engine) noexcept -> COM::Result<void> override {
        // The host's registry is the only registry: it is where dispatch lives
        // and where a path becomes a format. A plugin created without services
        // (a tool that calls it directly) simply is not registered anywhere.
        if (_services.importers != nullptr) {
            if (const auto reg = _services.importers->Register(static_cast<COM::IAssetImporter*>(this)); !reg.HasValue()) {
                return Refuse(reg.Error());
            }
        }
        return COM::Success;
    }

    auto OnTick(COM::IEngine*, float) noexcept -> COM::Result<void> override {
        return COM::Success;
    }

    auto OnBeforeRender(COM::IEngine*, float) noexcept -> COM::Result<void> override {
        return COM::Success;
    }

    auto OnAfterTick(COM::IEngine*, float) noexcept -> COM::Result<void> override {
        return COM::Success;
    }

    void OnStop(COM::IEngine* engine) noexcept override {
        if (_services.importers != nullptr) {
            (void)_services.importers->Unregister(static_cast<COM::IAssetImporter*>(this));
        }
        if (engine != nullptr) {
            if (engine->Graphics() != nullptr) {
                UnloadTextures(engine->Graphics());
            }
        }
    }

    // --- COM::IAssetImporter -------------------------------------------------

    auto FormatName() const noexcept -> COM::StringView override {
        return COM::StringView("gltf");
    }

    auto LoadFromBytes(
        COM::IAssetFileProvider*   files,
        COM::IAssetLibrary*        assets,
        COM::IGraphicsDevice*      graphics,
        COM::Span<const std::byte> bytes,
        COM::StringView            virtualPath,
        const COM::ChainInNode*    options
    ) noexcept -> COM::Result<uint64_t> override {
        if (assets == nullptr || graphics == nullptr) {
            return COM::Error::NullArgument;
        }
        if (bytes.size > 0 && bytes.data == nullptr) {
            return COM::Error::NullArgument;
        }
        if (virtualPath.size == 0 || virtualPath.data == nullptr) {
            return COM::Error::InvalidArgument;
        }

        GLTF::ImportOptions importOpts {};
        GLTF::UploadOptions uploadOpts {};
        if (const auto parsed = ParseOptions(options, importOpts, uploadOpts); !parsed.HasValue()) {
            return Refuse(parsed.Error());
        }

        const std::span<const uint8_t> rawBytes(
            reinterpret_cast<const uint8_t*>(bytes.data),
            bytes.size
        );
        const auto doc = GLTF::Decode(
            rawBytes,
            std::string_view(virtualPath.data, virtualPath.size),
            importOpts,
            files
        );
        if (!doc) {
            return Refuse(doc.error());
        }
        const auto uploaded = GLTF::Upload(*assets, *graphics, *doc, uploadOpts);
        if (!uploaded) {
            return Refuse(uploaded.error());
        }
        TrackTextures(*uploaded);
        return uploaded->hash;
    }

    auto LoadFromVirtualPath(
        COM::IAssetFileProvider* files,
        COM::IAssetLibrary*      assets,
        COM::IGraphicsDevice*    graphics,
        COM::StringView          virtualPath,
        const COM::ChainInNode*  options
    ) noexcept -> COM::Result<uint64_t> override {
        if (files == nullptr || assets == nullptr || graphics == nullptr) {
            return COM::Error::NullArgument;
        }
        if (virtualPath.size == 0 || virtualPath.data == nullptr) {
            return COM::Error::InvalidArgument;
        }

        GLTF::ImportOptions importOpts {};
        GLTF::UploadOptions uploadOpts {};
        if (const auto parsed = ParseOptions(options, importOpts, uploadOpts); !parsed.HasValue()) {
            return Refuse(parsed.Error());
        }

        const auto doc = GLTF::Read(*files, std::string_view(virtualPath.data, virtualPath.size), importOpts);
        if (!doc) {
            return Refuse(doc.error());
        }
        const auto uploaded = GLTF::Upload(*assets, *graphics, *doc, uploadOpts);
        if (!uploaded) {
            return Refuse(uploaded.error());
        }
        TrackTextures(*uploaded);
        return uploaded->hash;
    }

    void UnloadTextures(COM::IGraphicsDevice* graphics) noexcept override {
        if (graphics != nullptr) {
            for (const TextureID tex: _ownedTextures) {
                graphics->UnloadTexture(tex);
            }
        }
        _ownedTextures.clear();
    }

  private:
    COM::PluginServices _services {};

    static auto ParseOptions(
        const COM::ChainInNode* options,
        GLTF::ImportOptions&    importOpts,
        GLTF::UploadOptions&    uploadOpts
    ) noexcept -> COM::Result<void> {
        return COM::DispatchInChain<COM::AssetImportOptions, GLTF::ImportOptions>(
            options,
            [&]<typename T>(const T& value) noexcept {
                if constexpr (std::is_same_v<T, COM::AssetImportOptions>) {
                    uploadOpts.buildBLAS      = value.buildBLAS;
                    uploadOpts.buildColliders = value.buildColliders;
                } else if constexpr (std::is_same_v<T, GLTF::ImportOptions>) {
                    importOpts = value;
                }
            }
        );
    }

    void TrackTextures(const GLTF::Asset& asset) noexcept {
        if (!asset.ownsResources) {
            return;
        }
        for (const TextureID tex: asset.textures) {
            if (tex != TextureID {} &&
                std::find(_ownedTextures.begin(), _ownedTextures.end(), tex) == _ownedTextures.end()) {
                _ownedTextures.push_back(tex);
            }
        }
    }

    std::vector<TextureID> _ownedTextures {};
};

} // namespace

namespace ZHLN::COM {

ZHLN_EXPORT auto CreateAppLayerRaw(const ChainInNode* config) noexcept -> Result<IAppLayer*> {
    PluginServices services {};
    const auto     checked = DispatchInChain<PluginServices>(
        config,
        [&]<typename T>(const T& value) noexcept {
            if constexpr (std::is_same_v<T, PluginServices>) {
                services = value;
            }
        });
    if (!checked.HasValue()) {
        return checked.Error();
    }
    auto* instance = new (std::nothrow) GLTFPlugin(services);
    if (instance == nullptr) {
        return Error::AllocationFailed;
    }
    return static_cast<IAppLayer*>(instance);
}

} // namespace ZHLN::COM

template <>
ZHLN_EXPORT void ZHLN::COM::EntryPointWitness<&ZHLN::COM::CreateAppLayerRaw>::Seal() noexcept {}
