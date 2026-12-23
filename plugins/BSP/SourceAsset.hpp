// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Zahlen/COM/AssetTypes.hpp>
namespace ZHLN::BSP {
// Meshes transfer to the prefab cache at registration, and registered materials
// retain their bound textures directly via TextureManager refcounts. Upload
// drops its temporary texture creation refs before returning, so callers do not
// track or unload BSP textures manually.
struct SourceAsset {
    PrefabID id {};
};
} // namespace ZHLN::BSP
