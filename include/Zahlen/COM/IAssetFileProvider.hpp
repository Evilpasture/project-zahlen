// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/IAssetFileProvider.hpp
//
// The engine resolves virtual paths, it does not store them. Everything the
// asset library can be asked about a virtual path -- mount, unmount, exists,
// size, open -- is answered by whichever object the host installed, so
// libzahlen_engine.so performs no file I/O of its own and no unit under
// src/engine/ names a filesystem type.
//
// A host installs one through the session; `FS::CreateVfsFileProvider` is the
// ready-made implementation over the engine's own virtual file system, and a
// host that keeps its assets somewhere else implements this interface directly.
//
// Implementations are ordinary COM objects: created and destroyed where they
// live, never deleted through the interface.

#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <cstddef>
#include <cstdint>

namespace ZHLN::COM {

struct IVirtualFile;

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

  protected:
    ~IAssetFileProvider() = default;
};

static_assert(AuditInterfaceABI<IAssetFileProvider>(), "IAssetFileProvider violates the COM ABI rules.");

} // namespace ZHLN::COM
