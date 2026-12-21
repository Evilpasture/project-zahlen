// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The virtual file system: virtual paths in, bytes out.
//
// Nothing in this header names how a file is stored. A caller opens
// `data/textures/wall.ztex` and gets bytes whether those bytes are loose on
// disk, inside a `.pak` archive, or mapped from elsewhere; the archive's header
// layout, table-of-contents offset, compression codes and packed structs are
// `extensions/FileSystem/PakFormat.hpp`, which this header does not include and no
// public signature names. Mounts, catalogs, directory indexes and archives live
// behind `VirtualFileSystem::Impl`, so a change to any of them recompiles
// extensions/FileSystem rather than every consumer of a virtual path.

#include <Zahlen/Common.h>
#include <Zahlen/Core/Description.hpp>
#include <Zahlen/Core/Hash.hpp>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ZHLN::FS {

struct LoadCounter {
    std::atomic<uint32_t> remaining {0};

    void Wait() const noexcept {
        uint32_t current = remaining.load(std::memory_order::acquire);
        while (current != 0) {
            remaining.wait(current, std::memory_order::acquire);
            current = remaining.load(std::memory_order::acquire);
        }
    }
};

enum class VFSError : uint32_t {
    InvalidPath  ZHLN_ANNOTATION(Description<"Virtual or host path is empty, absolute, or attempts directory traversal"> {}) = 1,
    NotFound     ZHLN_ANNOTATION(Description<"Virtual file or mount target does not exist"> {})                              = 2,
    BadArchive   ZHLN_ANNOTATION(Description<"Archive header, table of contents, or entry layout is invalid"> {})            = 3,
    MountFailed  ZHLN_ANNOTATION(Description<"Directory or archive could not be mounted or was not mounted"> {})             = 4,
    ReadFailed   ZHLN_ANNOTATION(Description<"Virtual file could not be read or decompressed"> {})                           = 5,
    FileTooLarge ZHLN_ANNOTATION(Description<"Virtual file exceeds the caller or archive size limit"> {})                    = 6,
};

inline constexpr uint64_t kDefaultMaxReadBytes = 256ULL << 20;

constexpr auto HashPath(std::string_view path) noexcept -> uint64_t {
    return Hash64(path);
}

struct MountOptions {
    std::string_view virtualPrefix   = {};
    bool             caseInsensitive = false;
};

// Move-only RAII virtual file handle returned by VirtualFileSystem::Open /
// LoadSync / LoadAsync. Holds either a zero-copy slice of a memory-mapped
// backing store -- kept alive by an opaque shared pin, so the slice stays valid
// even if that store is later unmounted or replaced -- or an owned byte buffer
// for loose-directory and compressed reads.
class VirtualFile {
  public:
    VirtualFile() noexcept = default;
    ~VirtualFile() noexcept;

    VirtualFile(const VirtualFile&)                    = delete;
    auto operator=(const VirtualFile&) -> VirtualFile& = delete;

    VirtualFile(VirtualFile&& other) noexcept;
    auto operator=(VirtualFile&& other) noexcept -> VirtualFile&;

    [[nodiscard]] auto Bytes() const noexcept -> std::span<const std::byte>;
    [[nodiscard]] auto Text() const noexcept -> std::string_view;
    [[nodiscard]] auto Size() const noexcept -> size_t {
        return Bytes().size();
    }
    [[nodiscard]] auto Empty() const noexcept -> bool {
        return Bytes().empty();
    }
    [[nodiscard]] auto IsZeroCopy() const noexcept -> bool;

    // Transfers owned storage without copying; copies once when backed by a
    // zero-copy pinned slice.
    [[nodiscard]] auto IntoBytes() && -> std::vector<std::byte>;

  private:
    friend class VirtualFileSystem;

    [[gnu::visibility("hidden")]] explicit VirtualFile(std::vector<std::byte> owned) noexcept;

    // `storage` is only a lifetime anchor: the handle never asks it what it is,
    // so an archive, a mapping or shared memory all pin a slice the same way.
    [[gnu::visibility("hidden")]] VirtualFile(std::shared_ptr<const void> storage, std::span<const std::byte> slice) noexcept;

    std::shared_ptr<const void> _storagePin;
    std::span<const std::byte>  _pinned;
    std::vector<std::byte>      _owned;
};

struct AsyncLoad {
    uint64_t                              assetID = 0;
    std::expected<VirtualFile, VFSError> result  = std::unexpected(VFSError::NotFound);
};

// Virtual file system layering loose mounted directories above mounted archive
// files.
//
// Overlay precedence:
//   1. Mounted directories in reverse mount order (most recently mounted wins).
//   2. Mounted archives (`MountPak`), where later mounts override earlier catalog entries.
//
// Relative virtual paths are sanitized (`\` normalized to `/`, `.` collapsed, and
// absolute paths or `..` parent traversal segments rejected) so loose-file queries
// cannot escape any mounted directory root.
class VirtualFileSystem {
  public:
    VirtualFileSystem();
    ~VirtualFileSystem();

    VirtualFileSystem(const VirtualFileSystem&)            = delete;
    VirtualFileSystem& operator=(const VirtualFileSystem&) = delete;

    VirtualFileSystem(VirtualFileSystem&& other) noexcept;
    auto operator=(VirtualFileSystem&& other) noexcept -> VirtualFileSystem&;

    [[nodiscard]] auto MountPak(std::string_view pakFilePath) -> std::expected<void, VFSError>;
    [[nodiscard]] auto MountDirectory(std::string_view directoryPath, MountOptions options = {}) -> std::expected<void, VFSError>;
    [[nodiscard]] auto UnmountDirectory(std::string_view directoryPath) -> std::expected<void, VFSError>;

    [[nodiscard]] auto MountedDirectoryCount() const noexcept -> size_t;

    void               LoadAsync(std::span<AsyncLoad> requests, LoadCounter* counter) const;
    [[nodiscard]] auto LoadSync(uint64_t assetID) const -> std::expected<VirtualFile, VFSError>;

    [[nodiscard]] auto Exists(uint64_t assetID) const noexcept -> bool;
    [[nodiscard]] auto Exists(std::string_view virtualPath) const noexcept -> bool;

    [[nodiscard]] auto FileSize(std::string_view virtualPath) const -> std::expected<uint64_t, VFSError>;
    [[nodiscard]] auto Open(std::string_view virtualPath) const -> std::expected<VirtualFile, VFSError>;
    [[nodiscard]] auto ReadBytes(std::string_view virtualPath, uint64_t maxBytes = kDefaultMaxReadBytes) const
        -> std::expected<std::vector<std::byte>, VFSError>;
    [[nodiscard]] auto ReadText(std::string_view virtualPath, uint64_t maxBytes = kDefaultMaxReadBytes) const
        -> std::expected<std::string, VFSError>;

  private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};

} // namespace ZHLN::FS
