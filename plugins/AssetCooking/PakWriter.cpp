// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <AssetCooking/PakWriter.hpp>

namespace ZHLN::AssetCooking {

auto PackArchive(std::span<const PakInput> files) -> std::vector<std::byte> {
    return FS::BuildPak(files);
}

} // namespace ZHLN::AssetCooking
