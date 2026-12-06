# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later

# Runtime prefab cache, spawner, environment image service (COM::IAssetLibrary),
# and unified primitive/inline-material resource cache (COM::ISceneResourceCache).
# Extracted from src/engine/ so the core engine DSO owns zero asset/prefab caches.
# Both static hosts (linking zahlen_assets) and dynamic plugin hosts
# (--plugin assets / libzahlen_plugin_assets.so) share this single implementation.

add_library(zahlen_assets STATIC
    AssetManager.cpp
    PrefabFactory.cpp
    AssetLibrary.cpp
    EnvironmentSync.cpp
    SceneResourceCache.cpp
    TextureCache.cpp
)
add_library(Zahlen::Assets ALIAS zahlen_assets)

set_target_properties(zahlen_assets PROPERTIES
    CXX_STANDARD 26
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)

target_include_directories(zahlen_assets PUBLIC ${PROJECT_SOURCE_DIR}/plugins)
target_link_libraries(zahlen_assets
    PUBLIC zahlen_engine
    PRIVATE zahlen_toolkit zahlen_meshlet zahlen_warnings
)

if(COMMAND zahlen_enable_reflection)
    zahlen_enable_reflection(zahlen_assets)
endif()

if(COMMAND zahlen_add_plugin AND ZHLN_BUILD_EXTRAS)
    zahlen_add_plugin(zahlen_plugin_assets assets AssetsPlugin.cpp)
    target_link_libraries(zahlen_plugin_assets PRIVATE zahlen_assets zahlen_toolkit)
    configure_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/zahlen_plugin_assets.manifest.toml
        ${CMAKE_BINARY_DIR}/lib/zahlen_plugin_assets.manifest.toml
        COPYONLY
    )
endif()
