// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The `.pak` archive wire format: a header, 16-byte-aligned payloads, then a
// table of contents of fixed-size entries.
//
// `PakHeader` and `PakEntry` used to live in <Zahlen/FileSystem/VFS.hpp>, which
// meant every caller that only wanted to open `data/textures/wall.ztex` compiled
// `#pragma pack` structs, a format version, a TOC offset and two size asserts it
// could do nothing with. They live here instead, and this header is included by
// the archive reader and the archive writer and by nothing else: a caller of
// `FS::Open` never sees it, the VFS public header does not depend on it, and
// repacking the archive -- a new compression code, a checksum, a dictionary, an
// encryption trailer -- recompiles src/filesystem and the cooker, not the game.
//
// Both ends are the engine's, which is why the format sits inside the engine
// rather than in either user: a plugin may consume the public API and the engine
// may not depend on a plugin, so a layout shared by the runtime reader and the
// cooker has no home in either one's private tree. The layout-free door the
// cooker walks through is `FS::BuildPak` (Zahlen/FileSystem/PakWriter.hpp).

#include <cstddef>
#include <cstdint>

namespace ZHLN::FS::PakFormat {

#pragma pack(push, 1)

struct PakHeader {
    char     magic[4];
    uint32_t version;
    uint32_t entryCount;
    uint64_t tocOffset;
};

struct PakEntry {
    uint64_t pathHash;
    uint64_t offset;
    uint64_t compressedSize;
    uint64_t uncompressedSize;
    uint16_t compression;
    uint16_t flags;
};

#pragma pack(pop)

static_assert(sizeof(PakHeader) == 20, "PakHeader is the .pak header ABI: BuildPak writes it, MountPak maps it back.");
static_assert(sizeof(PakEntry) == 36, "PakEntry is the .pak TOC entry ABI: BuildPak writes it, MountPak maps it back.");

inline constexpr uint32_t kVersion          = 2;
inline constexpr size_t   kMagicLength      = 4;
inline constexpr char     kMagic[kMagicLength] = {'Z', 'P', 'A', 'K'};
inline constexpr size_t   kPayloadAlignment = 16;
inline constexpr uint32_t kMaxEntryCount    = 1'000'000;

// PakEntry::compression codes. `Stored` is what BuildPak emits; `Zstd` is what
// the reader decompresses for archives an earlier cooker zstd-compressed.
inline constexpr uint16_t kCompressionStored = 0;
inline constexpr uint16_t kCompressionZstd   = 2;

} // namespace ZHLN::FS::PakFormat
