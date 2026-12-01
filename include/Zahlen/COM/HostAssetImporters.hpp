// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/HostAssetImporters.hpp
//
// The host half of the importer seam: a ready-made COM::IAssetImporters over the
// provider the host owns, holding the importers that plugin .so files register
// in OnStart.
//
// Header-only and built into the host binary on purpose. Everything it touches --
// the provider, the mounts behind it, the plugin libraries -- belongs to the
// host, so dispatch never crosses back into the engine and no allocation moves
// between modules.
//
// Dispatch rule (unchanged from the engine it replaces): the format token after
// the last dot of the path selects the importer, compared case-insensitively,
// with "glb" accepted by the glTF importer.

#include <Zahlen/COM/IAssetFileProvider.hpp>
#include <Zahlen/COM/IAssetImporters.hpp>
#include <Zahlen/COM/IAssetImporter.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <new>
#include <string_view>
#include <utility>
#include <vector>

namespace ZHLN::COM {

namespace HostAssetImporterDetail {

[[nodiscard]] constexpr auto EqualIgnoreCase(std::string_view lhs, std::string_view rhs) noexcept -> bool {
    if (lhs.size() != rhs.size()) {
        return false;
    }
    for (size_t i = 0; i < lhs.size(); ++i) {
        const auto lower = [](char c) constexpr noexcept -> char {
            return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
        };
        if (lower(lhs[i]) != lower(rhs[i])) {
            return false;
        }
    }
    return true;
}

// The format token of a virtual path or an explicit format: everything after the
// last dot, with any "#"-suffix stripped.
[[nodiscard]] constexpr auto FormatToken(std::string_view formatOrPath) noexcept -> std::string_view {
    if (const size_t cut = formatOrPath.find_first_of("#?"); cut != std::string_view::npos) {
        formatOrPath = formatOrPath.substr(0, cut);
    }
    const size_t slash    = formatOrPath.find_last_of("/\\");
    const auto   filename = (slash == std::string_view::npos) ? formatOrPath : formatOrPath.substr(slash + 1);
    if (const size_t dot = filename.rfind('.'); dot != std::string_view::npos) {
        return filename.substr(dot + 1);
    }
    return filename;
}

} // namespace HostAssetImporterDetail

class HostAssetImporters final: public Implements<HostAssetImporters, IAssetImporters> {
  public:
    explicit HostAssetImporters(Ref<IAssetFileProvider> files) noexcept: _files(std::move(files)) {
    }

    // The provider this registry dispatches with; a host that links a loader
    // directly hands it over rather than making a second one.
    [[nodiscard]] auto FileProvider() const noexcept -> IAssetFileProvider* {
        return _files.Get();
    }

    [[nodiscard]] Result<void> Register(IAssetImporter* importer) noexcept override {
        if (importer == nullptr) {
            return Error::NullArgument;
        }
        const StringView format = importer->FormatName();
        if (format.data == nullptr || format.size == 0) {
            return Error::InvalidArgument;
        }
        for (const auto& existing: _importers) {
            if (existing.Get() == importer) {
                return {};
            }
        }
        _importers.emplace_back(importer);
        return {};
    }

    bool Unregister(IAssetImporter* importer) noexcept override {
        if (importer == nullptr) {
            return false;
        }
        for (auto it = _importers.begin(); it != _importers.end(); ++it) {
            if (it->Get() == importer) {
                _importers.erase(it);
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] bool Has(StringView formatOrPath) const noexcept override {
        if (formatOrPath.data == nullptr || formatOrPath.size == 0) {
            return false;
        }
        return Find(std::string_view(formatOrPath.data, formatOrPath.size)) != nullptr;
    }

    [[nodiscard]] Result<uint64_t> LoadFromVirtualPath(
        IAssetLibrary*     assets,
        IGraphicsDevice*   graphics,
        StringView         virtualPath,
        const ChainInNode* options
    ) noexcept override {
        if (assets == nullptr || graphics == nullptr || virtualPath.data == nullptr || virtualPath.size == 0) {
            return Error::NullArgument;
        }
        IAssetFileProvider* files = _files.Get();
        if (files == nullptr) {
            // No provider, no bytes: a loader handed no file seam is a host bug,
            // not a missing asset.
            return Error::UnsupportedExtension;
        }
        IAssetImporter* importer = Find(std::string_view(virtualPath.data, virtualPath.size));
        if (importer == nullptr) {
            return Error::NotRegistered;
        }
        return importer->LoadFromVirtualPath(files, assets, graphics, virtualPath, options);
    }

    [[nodiscard]] Result<uint64_t> LoadFromBytes(
        IAssetLibrary*        assets,
        IGraphicsDevice*      graphics,
        Span<const std::byte> bytes,
        StringView            virtualPath,
        const ChainInNode*    options
    ) noexcept override {
        if (assets == nullptr || graphics == nullptr || virtualPath.data == nullptr || virtualPath.size == 0) {
            return Error::NullArgument;
        }
        IAssetFileProvider* files = _files.Get();
        if (files == nullptr) {
            return Error::UnsupportedExtension;
        }
        IAssetImporter* importer = Find(std::string_view(virtualPath.data, virtualPath.size));
        if (importer == nullptr) {
            return Error::NotRegistered;
        }
        return importer->LoadFromBytes(files, assets, graphics, bytes, virtualPath, options);
    }

  private:
    [[nodiscard]] auto Find(std::string_view formatOrPath) const noexcept -> IAssetImporter* {
        using namespace HostAssetImporterDetail;
        const std::string_view token = FormatToken(formatOrPath);
        if (token.empty()) {
            return nullptr;
        }
        // Later registrations win, so a host can load a format-replacing plugin
        // without unloading the one it overrides.
        for (auto it = _importers.rbegin(); it != _importers.rend(); ++it) {
            IAssetImporter* candidate = it->Get();
            if (candidate == nullptr) {
                continue;
            }
            const StringView format = candidate->FormatName();
            if (format.data == nullptr || format.size == 0) {
                continue;
            }
            const std::string_view name(format.data, format.size);
            if (EqualIgnoreCase(name, token)) {
                return candidate;
            }
            if (EqualIgnoreCase(name, "gltf") && EqualIgnoreCase(token, "glb")) {
                return candidate;
            }
        }
        return nullptr;
    }

    Ref<IAssetFileProvider>          _files;
    std::vector<Ref<IAssetImporter>> _importers;
};

// One registry over `files` (see MakeHostAssetFileProvider). Pass it to
// IAppLayer plugins through COM::PluginServices, or call it directly from host
// code that resolves a path to a prefab.
[[nodiscard]] inline auto MakeHostAssetImporters(Ref<IAssetFileProvider> files) noexcept -> Ref<IAssetImporters> {
    auto* registry = new (std::nothrow) HostAssetImporters(std::move(files));
    if (registry == nullptr) {
        return {};
    }
    return Ref<IAssetImporters>::Adopt(registry);
}

} // namespace ZHLN::COM
