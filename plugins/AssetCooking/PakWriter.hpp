// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// AssetCooking/PakWriter.hpp
//
// The ZPAK archive writer: in-memory (virtualPath, bytes) pairs in, one
// archive byte stream out. No manifest.txt, no filesystem -- the caller
// decides what goes in and where the bytes land.
//
// The archive layout itself is not this library's: it belongs to the engine,
// which also reads archives, and is written by `FS::BuildPak`. This header is
// the cooker's name for that door, kept so existing callers do not move.

#include <Zahlen/FileSystem/PakWriter.hpp>
#include <cstddef>
#include <span>
#include <vector>

namespace ZHLN::AssetCooking {

// The virtual path a caller will later Open, and the bytes to store under it.
using PakInput = FS::PakFile;

// Header + 16-byte-aligned payloads + TOC, in the layout the runtime VFS reads.
[[nodiscard]] auto PackArchive(std::span<const PakInput> files) -> std::vector<std::byte>;

} // namespace ZHLN::AssetCooking
