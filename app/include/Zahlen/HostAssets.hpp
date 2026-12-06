// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/HostAssets.hpp
//
// One object, per host, that owns the files and the formats.
//
// A process that loads assets needs two things the engine deliberately does not
// have: somewhere the bytes actually live (a mounted directory, a .pak, a
// network cache, a wasm MEMFS) and the set of importer plugins that know what
// those bytes mean. Both are host policy, so both are here, in one class that
// implements the two host-side COM interfaces:
//
//   * COM::IAssetFileProvider -- mounts, resolves a virtual path and hands back
//     the bytes. This is the only object in the tree that touches a disk.
//   * COM::IAssetImporters    -- the registry a format plugin registers itself
//     into in OnStart, and the dispatcher that turns a path into a decoded,
//     registered prefab.
//
// They are one class because they are one decision. Splitting them left every
// host holding two objects and a factory for each, and left a seam on
// IAssetLibrary through which the engine took a reference to somebody else's
// filesystem -- the engine could not read a path, but it could hold the thing
// that could, which is the same coupling wearing a handle. Now the engine holds
// neither: it caches what an importer registered, and a prefab reaches it as
// the hash of its virtual path.
//
// Two kinds of host exist and both use this class; the difference is who holds
// the reference.
//
// A program built on the application facade never touches it: `ZHLN::App` owns
// one, mounts through `MountPak`/`MountDirectory` and hands the halves out as
// `Files()` / `Importers()`.
//
//     ZHLN::App app;
//     app.MountDirectory("assets", "models").AddLayer(GameLayer {.files = app.Files()});
//     return app.Main(argc, argv);
//
// A host with its own `main()` -- a tools binary, a benchmark, a test fixture --
// creates one itself and keeps it alive for the whole run:
//
//     auto assets = ZHLN::Host::HostAssets::Create();
//     const auto library = engine->Services()->Query<ZHLN::COM::IAssetLibrary>();
//     const auto prefab  = assets->LoadPrefab(library.Get(), engine->Graphics(), engine->Simulation(), "models/foo.glb");
//     const std::vector<ZHLN::Entity> parts = library->Instantiate(prefab.Value());
//     if (parts.empty()) { /* the prefab never registered, or would not spawn */ }
//
// Either way the object is host code and outlives the engine. Dynamically
// loaded plugins discover its COM::IAssetFileProvider and COM::IAssetImporters
// interfaces through IEngine::Services() (COM::IServiceRegistry), which
// Application.cpp populates before running any installer or layer OnStart.
//
// A platform with no filesystem of its own -- wasm, a dedicated server, a
// console container -- writes its own thirty-line COM::IAssetFileProvider and
// never includes this file at all. Nothing under include/Zahlen/ names a
// filesystem, and nothing there can be constructed into one.
//
// Header-only on purpose: the mounts, the importer references and every plugin
// library they point into belong to the host binary, so no allocation crosses a
// module boundary and nothing here is ever dlclosed while a pointer to it lives.

#include <Zahlen/COM/IAssetFileProvider.hpp>
#include <Zahlen/COM/IAssetImporter.hpp>
#include <Zahlen/COM/IAssetImporters.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/IVirtualFile.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Log.hpp>
#include <FileSystem/Paths.hpp>
#include <FileSystem/VFS.hpp>
#include <cstddef>
#include <cstdint>
#include <new>
#include <string_view>
#include <utility>
#include <vector>

namespace ZHLN::Host {

namespace HostDetail {

// Refcounted view over an FS::VirtualFile: the pin IS the handle, so an
// uncompressed .pak entry stays zero-copy from the archive to the caller.
class VirtualFile final: public COM::Implements<VirtualFile, COM::IVirtualFile> {
  public:
    explicit VirtualFile(FS::VirtualFile file) noexcept: _file(std::move(file)) {
    }

    [[nodiscard]] COM::Span<const std::byte> Bytes() const noexcept override {
        const auto bytes = _file.Bytes();
        return COM::Span<const std::byte>(bytes.data(), bytes.size());
    }

    [[nodiscard]] bool IsZeroCopy() const noexcept override {
        return _file.IsZeroCopy();
    }

  private:
    FS::VirtualFile _file;
};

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

// The VFS speaks its own enum; the provider speaks COM::AssetFileError. The two
// are one to one, and nothing is written down on the way across: a miss here is
// a question the caller asked, and "no" is the answer. Probing for an optional
// sidecar is normal traffic, so a log line per miss was noise; whoever decides a
// miss matters logs it once, with the code in hand.
[[nodiscard]] constexpr auto MapVfsError(const FS::VFSError failure) noexcept -> COM::AssetFileError {
    switch (failure) {
        case FS::VFSError::InvalidPath:  return COM::AssetFileError::InvalidArgument;
        case FS::VFSError::NotFound:     return COM::AssetFileError::NotFound;
        case FS::VFSError::BadArchive:   return COM::AssetFileError::BadArchive;
        case FS::VFSError::MountFailed:  return COM::AssetFileError::MountFailed;
        case FS::VFSError::ReadFailed:   return COM::AssetFileError::ReadFailed;
        case FS::VFSError::FileTooLarge: return COM::AssetFileError::FileTooLarge;
    }
    return COM::AssetFileError::ReadFailed;
}

} // namespace HostDetail

// The host's asset context: mounts, reads, registers, dispatches.
//
// Both interfaces are implemented by this one object, so a host passes `this`
// (via `Files()` / `Importers()`, or by naming the interface it needs) into
// every seam that asks for one, and nothing has to agree on ownership beyond
// "the host outlives its engine".
class HostAssets final:
    public COM::Implements<HostAssets, COM::IAssetFileProvider, COM::IAssetImporters> {
  public:
    // Mounts `pakName` when the process can find it; a missing pak is not an
    // error here, it just leaves the virtual tree empty until the host mounts
    // something itself.
    [[nodiscard]] static auto Create(std::string_view pakName = "data/base.pak") noexcept -> COM::Ref<HostAssets> {
        auto* assets = new (std::nothrow) HostAssets(pakName);
        if (assets == nullptr) {
            return {};
        }
        return COM::Ref<HostAssets>::Adopt(assets);
    }

    HostAssets(const HostAssets&)            = delete;
    auto operator=(const HostAssets&) -> HostAssets& = delete;
    HostAssets(HostAssets&&)                 = delete;
    auto operator=(HostAssets&&) -> HostAssets& = delete;

    // --- COM::IAssetFileProvider: the only file surface in the process ------

    [[nodiscard]] auto VirtualFileSystem() noexcept -> FS::VirtualFileSystem& {
        return _vfs;
    }

    [[nodiscard]] COM::Result<void, COM::AssetFileError> MountDirectory(
        COM::StringView hostPath, COM::StringView virtualPrefix, bool caseInsensitive
    ) noexcept override {
        const auto mounted = _vfs.MountDirectory(
            static_cast<std::string_view>(hostPath),
            FS::MountOptions {.virtualPrefix = static_cast<std::string_view>(virtualPrefix), .caseInsensitive = caseInsensitive}
        );
        if (!mounted) {
            return HostDetail::MapVfsError(mounted.error());
        }
        return COM::Success;
    }

    [[nodiscard]] COM::Result<void, COM::AssetFileError> MountPak(COM::StringView hostPath) noexcept override {
        const auto mounted = _vfs.MountPak(static_cast<std::string_view>(hostPath));
        if (!mounted) {
            return HostDetail::MapVfsError(mounted.error());
        }
        return COM::Success;
    }

    [[nodiscard]] COM::Result<void, COM::AssetFileError> UnmountDirectory(COM::StringView hostPath) noexcept override {
        const auto unmounted = _vfs.UnmountDirectory(static_cast<std::string_view>(hostPath));
        if (!unmounted) {
            return HostDetail::MapVfsError(unmounted.error());
        }
        return COM::Success;
    }

    [[nodiscard]] bool VirtualFileExists(COM::StringView virtualPath) const noexcept override {
        return _vfs.Exists(static_cast<std::string_view>(virtualPath));
    }

    [[nodiscard]] COM::Result<uint64_t, COM::AssetFileError> VirtualFileSize(COM::StringView virtualPath) const noexcept override {
        const auto size = _vfs.FileSize(static_cast<std::string_view>(virtualPath));
        if (!size) {
            return HostDetail::MapVfsError(size.error());
        }
        return *size;
    }

    [[nodiscard]] COM::Result<COM::IVirtualFile*, COM::AssetFileError> AcquireVirtualFile(COM::StringView virtualPath) const noexcept override {
        auto opened = _vfs.Open(static_cast<std::string_view>(virtualPath));
        if (!opened) {
            return HostDetail::MapVfsError(opened.error());
        }
        auto* file = new (std::nothrow) HostDetail::VirtualFile(std::move(*opened));
        if (file == nullptr) {
            return COM::AssetFileError::AllocationFailed;
        }
        return static_cast<COM::IVirtualFile*>(file);
    }

    // --- COM::IAssetImporters: which format claims which path --------------

    [[nodiscard]] COM::Result<void, COM::AssetImportError> Register(COM::IAssetImporter* importer) noexcept override {
        if (importer == nullptr) {
            return COM::AssetImportError::InvalidArgument;
        }
        const COM::StringView format = importer->FormatName();
        if (format.data == nullptr || format.size == 0) {
            return COM::AssetImportError::InvalidArgument;
        }
        for (const auto& existing: _importers) {
            if (existing.Get() == importer) {
                return COM::Success;
            }
        }
        _importers.emplace_back(importer);
        return COM::Success;
    }

    bool Unregister(COM::IAssetImporter* importer) noexcept override {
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

    [[nodiscard]] bool Has(COM::StringView formatOrPath) const noexcept override {
        if (formatOrPath.data == nullptr || formatOrPath.size == 0) {
            return false;
        }
        return Find(std::string_view(formatOrPath.data, formatOrPath.size)) != nullptr;
    }

    [[nodiscard]] COM::Result<uint64_t, COM::AssetImportError> LoadFromVirtualPath(
        COM::IAssetLibrary*     assets,
        COM::IGraphicsDevice*   graphics,
        COM::ISimulation*       simulation,
        COM::StringView         virtualPath,
        const COM::ChainInNode* options
    ) noexcept override {
        if (assets == nullptr || graphics == nullptr || virtualPath.data == nullptr || virtualPath.size == 0) {
            return COM::AssetImportError::InvalidArgument;
        }
        COM::IAssetImporter* importer = Find(std::string_view(virtualPath.data, virtualPath.size));
        if (importer == nullptr) {
            return COM::AssetImportError::NotRegistered;
        }
        return importer->LoadFromVirtualPath(this, assets, graphics, simulation, virtualPath, options);
    }

    [[nodiscard]] COM::Result<uint64_t, COM::AssetImportError> LoadFromBytes(
        COM::IAssetLibrary*        assets,
        COM::IGraphicsDevice*      graphics,
        COM::ISimulation*          simulation,
        COM::Span<const std::byte> bytes,
        COM::StringView            virtualPath,
        const COM::ChainInNode*    options
    ) noexcept override {
        if (assets == nullptr || graphics == nullptr || virtualPath.data == nullptr || virtualPath.size == 0) {
            return COM::AssetImportError::InvalidArgument;
        }
        COM::IAssetImporter* importer = Find(std::string_view(virtualPath.data, virtualPath.size));
        if (importer == nullptr) {
            return COM::AssetImportError::NotRegistered;
        }
        return importer->LoadFromBytes(this, assets, graphics, simulation, bytes, virtualPath, options);
    }

    // --- Host conveniences --------------------------------------------------

    // The two interfaces this object carries, registered separately on
    // IEngine::Services() for callers and format plugins that want one of them.
    [[nodiscard]] auto Files() noexcept -> COM::IAssetFileProvider* {
        return this;
    }

    [[nodiscard]] auto Importers() noexcept -> COM::IAssetImporters* {
        return this;
    }

    // `assets->LoadPrefab(path)` used to live on the engine, which meant the
    // engine had to hold the provider that opened the file. It reads the same
    // way here and the engine only ever sees the registered hash.
    [[nodiscard]] auto LoadPrefab(
        COM::IAssetLibrary*     assets,
        COM::IGraphicsDevice*   graphics,
        COM::ISimulation*       simulation,
        std::string_view        virtualPath,
        const COM::ChainInNode* options = nullptr
    ) noexcept -> COM::Result<uint64_t, COM::AssetImportError> {
        return LoadFromVirtualPath(
            assets, graphics, simulation, COM::StringView(virtualPath.data(), virtualPath.size()), options
        );
    }

  private:
    explicit HostAssets(std::string_view pakName) {
        if (const auto pak = FS::Paths::FindDataFile(pakName)) {
            (void) _vfs.MountPak(pak->string());
        }
    }

    [[nodiscard]] auto Find(std::string_view formatOrPath) const noexcept -> COM::IAssetImporter* {
        using namespace HostDetail;
        const std::string_view token = FormatToken(formatOrPath);
        if (token.empty()) {
            return nullptr;
        }
        // Later registrations win, so a host can load a format-replacing plugin
        // without unloading the one it overrides -- and "glb" is a glTF file
        // with a shorter name.
        for (auto it = _importers.rbegin(); it != _importers.rend(); ++it) {
            COM::IAssetImporter* candidate = it->Get();
            if (candidate == nullptr) {
                continue;
            }
            const COM::StringView format = candidate->FormatName();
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

    FS::VirtualFileSystem                      _vfs;
    std::vector<COM::Ref<COM::IAssetImporter>> _importers;
};

} // namespace ZHLN::Host
