// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/HostAssetFileProvider.hpp
//
// The host half of the asset file seam: a ready-made COM::IAssetFileProvider
// over the engine's virtual file system, owning that VFS and, by default,
// mounting `data/base.pak` if it can find it.
//
// It is header-only and built into the host binary on purpose. The engine takes
// its own reference, so `MakeHostAssetFileProvider()` can be handed straight to
// `IAssetLibrary::SetFileProvider` as a temporary: the provider, its VFS and
// every mount behind it live exactly as long as the engine that asked for them,
// and every allocation they make is released by the same module that made it.
//
// A host that keeps its assets somewhere else implements
// COM::IAssetFileProvider itself and never includes this header.

#include <Zahlen/COM/IAssetFileProvider.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/FileSystem/Paths.hpp>
#include <Zahlen/FileSystem/VFS.hpp>
#include <cstddef>
#include <cstdint>
#include <new>
#include <string_view>
#include <utility>

namespace ZHLN::COM {

// Refcounted view over an FS::VirtualFile: the pin IS the handle, so an
// uncompressed .pak entry stays zero-copy from the archive to the caller.
class HostAssetVirtualFile final: public Implements<HostAssetVirtualFile, IVirtualFile> {
  public:
    explicit HostAssetVirtualFile(FS::VirtualFile file) noexcept: _file(std::move(file)) {
    }

    [[nodiscard]] Span<const std::byte> Bytes() const noexcept override {
        const auto bytes = _file.Bytes();
        return Span<const std::byte>(bytes.data(), bytes.size());
    }

    [[nodiscard]] bool IsZeroCopy() const noexcept override {
        return _file.IsZeroCopy();
    }

  private:
    FS::VirtualFile _file;
};

class HostAssetFileProvider final: public Implements<HostAssetFileProvider, IAssetFileProvider> {
  public:
    HostAssetFileProvider() noexcept = default;

    // Mounts `pakName` when the process can find it; a missing pak is not an
    // error here, it just leaves the virtual tree empty until the host mounts
    // something itself.
    explicit HostAssetFileProvider(std::string_view pakName) {
        if (const auto pak = FS::Paths::FindDataFile(pakName)) {
            (void) _vfs.MountPak(pak->string());
        }
    }

    [[nodiscard]] auto VirtualFileSystem() noexcept -> FS::VirtualFileSystem& {
        return _vfs;
    }

    [[nodiscard]] Result<void> MountDirectory(StringView hostPath, StringView virtualPrefix, bool caseInsensitive) noexcept override {
        const auto mounted = _vfs.MountDirectory(
            static_cast<std::string_view>(hostPath),
            FS::MountOptions {.virtualPrefix = static_cast<std::string_view>(virtualPrefix), .caseInsensitive = caseInsensitive}
        );
        if (!mounted) {
            return mounted.error();
        }
        return {};
    }

    [[nodiscard]] Result<void> MountPak(StringView hostPath) noexcept override {
        const auto mounted = _vfs.MountPak(static_cast<std::string_view>(hostPath));
        if (!mounted) {
            return mounted.error();
        }
        return {};
    }

    [[nodiscard]] Result<void> UnmountDirectory(StringView hostPath) noexcept override {
        const auto unmounted = _vfs.UnmountDirectory(static_cast<std::string_view>(hostPath));
        if (!unmounted) {
            return unmounted.error();
        }
        return {};
    }

    [[nodiscard]] bool VirtualFileExists(StringView virtualPath) const noexcept override {
        return _vfs.Exists(static_cast<std::string_view>(virtualPath));
    }

    [[nodiscard]] Result<uint64_t> VirtualFileSize(StringView virtualPath) const noexcept override {
        const auto size = _vfs.FileSize(static_cast<std::string_view>(virtualPath));
        if (!size) {
            return size.error();
        }
        return *size;
    }

    [[nodiscard]] Result<IVirtualFile*> OpenVirtualFileRaw(StringView virtualPath) const noexcept override {
        auto opened = _vfs.Open(static_cast<std::string_view>(virtualPath));
        if (!opened) {
            return opened.error();
        }
        auto* file = new (std::nothrow) HostAssetVirtualFile(std::move(*opened));
        if (file == nullptr) {
            return Error::AllocationFailed;
        }
        return static_cast<IVirtualFile*>(file);
    }

  private:
    FS::VirtualFileSystem _vfs;
};

// One reference to a provider that owns `data/base.pak` (when present). Pass it
// to IAssetLibrary::SetFileProvider; the engine keeps its own reference.
[[nodiscard]] inline auto MakeHostAssetFileProvider(std::string_view pakName = "data/base.pak") noexcept -> Ref<IAssetFileProvider> {
    auto* provider = new (std::nothrow) HostAssetFileProvider(pakName);
    if (provider == nullptr) {
        return {};
    }
    return Ref<IAssetFileProvider>::Adopt(provider);
}

} // namespace ZHLN::COM
