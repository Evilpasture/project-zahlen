// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "filesystem/PakFormat.hpp"
#include <Zahlen/Core/AssetID.hpp>
#include <Zahlen/FileSystem/PakWriter.hpp>
#include <cstring>
#include <vector>

namespace ZHLN::FS {

auto BuildPak(std::span<const PakFile> files) -> std::vector<std::byte> {
    using namespace PakFormat;

    std::vector<PakEntry>  entries;
    std::vector<std::byte> payload;
    entries.reserve(files.size());

    for (const PakFile& file: files) {
        const size_t padding = (kPayloadAlignment - (payload.size() % kPayloadAlignment)) % kPayloadAlignment;
        payload.insert(payload.end(), padding, std::byte {0});

        PakEntry entry {};
        entry.pathHash         = HashAssetPath(file.virtualPath);
        entry.offset           = sizeof(PakHeader) + static_cast<uint64_t>(payload.size());
        entry.compressedSize   = static_cast<uint64_t>(file.data.size());
        entry.uncompressedSize = static_cast<uint64_t>(file.data.size());
        entry.compression      = kCompressionStored;
        entry.flags            = 0;
        entries.push_back(entry);
        payload.insert(payload.end(), file.data.begin(), file.data.end());
    }

    PakHeader header {};
    std::memcpy(header.magic, kMagic, kMagicLength);
    header.version    = kVersion;
    header.entryCount = static_cast<uint32_t>(entries.size());
    header.tocOffset  = sizeof(PakHeader) + static_cast<uint64_t>(payload.size());

    std::vector<std::byte> out;
    out.reserve(sizeof(PakHeader) + payload.size() + (entries.size() * sizeof(PakEntry)));

    const auto append = [&out](const void* data, size_t size) {
        const auto* first = static_cast<const std::byte*>(data);
        out.insert(out.end(), first, first + size);
    };
    append(&header, sizeof(PakHeader));
    out.insert(out.end(), payload.begin(), payload.end());
    if (!entries.empty()) {
        append(entries.data(), entries.size() * sizeof(PakEntry));
    }
    return out;
}

} // namespace ZHLN::FS
