// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/PluginServices.hpp
//
// What the host hands a plugin besides the engine: the file seam it owns and the
// importer registry it owns. Delivered as a ChainInNode in the plugin's
// CreateAppLayerRaw config, so a plugin that needs neither can ignore it and a
// plugin that needs one takes it without the host growing a second entry point.
//
// Pointers, because both objects outlive every plugin the host loads: the host
// keeps the references, the plugin only borrows them.

#include <Zahlen/Core/COM/Chain.hpp>
#include <type_traits>

namespace ZHLN::COM {

struct IAssetFileProvider;
struct IAssetImporters;

struct PluginServices {
    // Host-owned asset file provider: the object that owns the mounts.
    IAssetFileProvider* files = nullptr;
    // Host-owned importer registry, for loaders that resolve a path to a prefab.
    IAssetImporters* importers = nullptr;
};

static_assert(std::is_standard_layout_v<PluginServices> && std::is_trivially_copyable_v<PluginServices>);

} // namespace ZHLN::COM
