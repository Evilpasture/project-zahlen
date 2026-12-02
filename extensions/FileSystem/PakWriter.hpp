// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Writing `.pak` archives without knowing what a `.pak` is.
//
// The archive's binary layout -- header fields, entry fields, table-of-contents
// offset, alignment, format version -- is `extensions/FileSystem/PakFormat.hpp`, which
// nothing outside extensions/FileSystem includes. A caller that wants to produce an
// archive names virtual paths and bytes and gets bytes back; the same is true of
// the caller that reads one (`FS::VirtualFileSystem::MountPak` /
// `Open`). Repacking the format therefore moves neither of these signatures.

#include <Zahlen/Common.h>
#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

namespace ZHLN::FS {

// One file to place in an archive: the virtual path a caller will later pass to
// `VirtualFileSystem::Open`, and the bytes to store under it. `data` only has to
// outlive the call.
struct PakFile {
    std::string_view           virtualPath;
    std::span<const std::byte> data;
};

// Serializes `files` into one `.pak` archive byte stream under the virtual paths
// given: header, 16-byte-aligned payloads, then the table of contents.
//
// `zcook pak` reaches the format through this function (via
// `AssetCooking::PackArchive`), and `MountPak` reads back what it writes, so the
// two ends of the format share one definition without sharing it with anyone
// else. Payloads are stored uncompressed.
[[nodiscard]] auto BuildPak(std::span<const PakFile> files) -> std::vector<std::byte>;

} // namespace ZHLN::FS
