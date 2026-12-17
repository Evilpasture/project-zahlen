# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later

# Dedicated meshlet partitioning helper (Zahlen::Meshlet). Kept separate from
# zahlen_asset_cooking so runtime importers (glTF, BSP, Terrain) can partition
# geometry without pulling in stb_truetype, zahlen_image, or zahlen_filesystem.
add_library(zahlen_meshlet STATIC Meshlet.cpp)
add_library(Zahlen::Meshlet ALIAS zahlen_meshlet)
set_target_properties(zahlen_meshlet PROPERTIES
    CXX_STANDARD 26
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)
target_include_directories(zahlen_meshlet PUBLIC ${PROJECT_SOURCE_DIR}/plugins)
target_link_libraries(zahlen_meshlet
    PUBLIC zahlen_engine
    PRIVATE meshoptimizer zahlen_warnings
)
zahlen_enable_reflection(zahlen_meshlet)

# Offline/host-side codecs and bakers: the single reusable cooking library
# (Zahlen::AssetCooking). Configured from plugins/CMakeLists.txt, or from
# the root when only the cooker CLI is enabled -- never from AssetPipeline.
# A host may opt in to decoding source environments or baking meshes,
# animations, fonts and archives without pulling in the zcook CLI.
set(ASSET_COOKING_SOURCES EnvironmentPreparation.cpp RadianceDecoder.cpp RadianceEncoder.cpp MeshCook.cpp AnimCook.cpp PakWriter.cpp)

# The font baker is the only file that touches stb_truetype: keep the header
# search root on an OBJECT library so it never leaks into other sources.
add_library(zahlen_asset_cooking_font OBJECT FontBake.cpp)
target_link_libraries(zahlen_asset_cooking_font PRIVATE zahlen_engine zahlen_font_codec)
target_include_directories(zahlen_asset_cooking_font PRIVATE ${PROJECT_SOURCE_DIR}/plugins)
target_include_directories(zahlen_asset_cooking_font SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/extern/stb)
set_target_properties(zahlen_asset_cooking_font PROPERTIES CXX_STANDARD 26 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON)
zahlen_enable_reflection(zahlen_asset_cooking_font)
list(APPEND ASSET_COOKING_SOURCES $<TARGET_OBJECTS:zahlen_asset_cooking_font>)

add_library(zahlen_asset_cooking STATIC ${ASSET_COOKING_SOURCES})
set_target_properties(zahlen_asset_cooking PROPERTIES
    CXX_STANDARD 26
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)

target_include_directories(zahlen_asset_cooking PUBLIC ${PROJECT_SOURCE_DIR}/plugins)
target_include_directories(zahlen_asset_cooking PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(zahlen_asset_cooking PRIVATE zahlen_image zahlen_font_codec)
# zahlen_filesystem used to be folded into libzahlen_engine.so, so linking its
# objects here as well put a second VirtualFileSystem -- and a second TaskSystem
# scheduler -- in front of the .so on every consumer's link line. The archive is
# a host library now and the engine exports no ZHLN::FS symbol at all, so this is
# the only definition of VirtualFileSystem on that line; the TaskSystem itself
# still comes from the .so, exactly once. PUBLIC because RadianceDecoder.hpp
# takes a const FS::VirtualFileSystem&.
target_link_libraries(zahlen_asset_cooking
    PUBLIC zahlen_engine zahlen_filesystem zahlen_meshlet
    PRIVATE zahlen_warnings
)

# The cookers' own error enums annotate every enumerator with ZHLN_ANNOTATION,
# so their diagnostic names and format strings are baked in by the reflection
# configuration -- the same build option the engine and the other plugins use.
zahlen_enable_reflection(zahlen_asset_cooking)
