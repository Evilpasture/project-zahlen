// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The one explicit installation entry point for the asset services. A host
// that creates its engine without App (raw CreateEngine samples, the editor,
// test harnesses) calls InstallAssetServices once and keeps the returned
// struct alive for as long as the engine lives; App hosts never call it --
// App loads the assets plugin, whose OnStart performs the same creation
// through the plugin seam. This is create + register + own, spelled out:
// there is no get-or-create and no ambient lookup hidden inside it.

#include <Assets/AssetLibrary.hpp>
#include <Assets/SceneResourceCache.hpp>
#include <Assets/TextureCache.hpp>

#include <Zahlen/COM/IServiceRegistry.hpp>

namespace ZHLN::Assets {

struct AssetServices {
    COM::Ref<IAssetLibrary>       library {};
    COM::Ref<ISceneResourceCache> cache {};
    COM::Ref<ITextureCache>       textures {};

    [[nodiscard]] explicit operator bool() const noexcept {
        return library && cache && textures;
    }
};

[[nodiscard]] inline auto InstallAssetServices(IEngine& engine) -> AssetServices {
    AssetServices out;
    auto* services = engine.Services();
    if (services == nullptr) {
        return out;
    }
    out.library  = CreateAssetLibrary(engine);
    out.cache    = CreateSceneResourceCache(engine);
    out.textures = CreateTextureCache(engine);
    if (!out) {
        return {};
    }
    if (!services->Register<IAssetLibrary>(out.library.Get()).HasValue() ||
        !services->Register<ISceneResourceCache>(out.cache.Get()).HasValue() ||
        !services->Register<ITextureCache>(out.textures.Get()).HasValue()) {
        return {};
    }
    return out;
}

} // namespace ZHLN::Assets
