// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/IAssetFileProvider.hpp
//
// The host's file seam. Everything that can be asked about a virtual path --
// mount, unmount, exists, size, open -- is answered by whichever object the
// host owns, so libzahlen_engine.so performs no file I/O of its own and no unit
// under src/engine/ names a filesystem type.
//
// Loaders take this pointer directly: `IAssetImporter::LoadFromVirtualPath`
// hands the plugin the provider the host installed, and a host that links a
// loader into its own binary passes its provider to that loader itself. Nothing
// reads a file "through the engine" any more; the engine only ever sees bytes
// and cache keys.
//
// `ZHLN::Host::HostAssets` is the ready-made implementation over an
// FS::VirtualFileSystem, and a host that keeps its assets somewhere else
// implements this interface directly. That implementation is host code and
// lives with the host (app/include/Zahlen/HostAssets.hpp): this directory
// declares interfaces, and nothing here names a filesystem.
//
// Implementations are ordinary COM objects: created and destroyed where they
// live, never deleted through the interface.

#include <Zahlen/COM/IVirtualFile.hpp>
#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <cstddef>
#include <cstdint>
#include <expected>

namespace ZHLN::COM {

// Paths are the same strings IAssetLibrary takes: `hostPath` is an OS path the
// provider may open, `virtualPath` is what the engine and plugins resolve
// against. Uncompressed archive entries should open zero-copy and pin whatever
// backs the slice for as long as the returned IVirtualFile lives.
struct IAssetFileProvider: IObject {
    [[nodiscard]] virtual Result<void> MountDirectory(StringView hostPath, StringView virtualPrefix, bool caseInsensitive) noexcept = 0;
    [[nodiscard]] virtual Result<void> MountPak(StringView hostPath) noexcept                                                       = 0;
    [[nodiscard]] virtual Result<void> UnmountDirectory(StringView hostPath) noexcept                                               = 0;

    [[nodiscard]] virtual bool                  VirtualFileExists(StringView virtualPath) const noexcept  = 0;
    [[nodiscard]] virtual Result<uint64_t>      VirtualFileSize(StringView virtualPath) const noexcept    = 0;
    [[nodiscard]] virtual Result<IVirtualFile*> OpenVirtualFileRaw(StringView virtualPath) const noexcept = 0;

    // --- Ergonomics: compiled in the consumer's TU, never in the library ---

    // The bytes are borrowed for as long as the returned view lives; a provider
    // that opened a slice of a mapped archive keeps that mapping pinned.
    [[nodiscard]] auto OpenVirtualFile(StringView virtualPath) const noexcept -> std::expected<Ref<IVirtualFile>, Error> {
        const Result<IVirtualFile*> opened = OpenVirtualFileRaw(virtualPath);
        if (!opened.HasValue()) return std::unexpected(opened.Error());
        if (opened.Value() == nullptr) return std::unexpected(Error::NullArgument);
        return Ref<IVirtualFile>::Adopt(opened.Value());
    }

  protected:
    ~IAssetFileProvider() = default;
};

static_assert(AuditInterfaceABI<IAssetFileProvider>(), "IAssetFileProvider violates the COM ABI rules.");

} // namespace ZHLN::COM
