# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later

# Asset-format and codec plugins. Each plugin owns its target and its optional
# third-party dependencies; this file only establishes the shared serializer
# target and the dependency order between plugins.
#
# AssetCooking lives here like every other plugin; the cooker library links
# it, and Toolchains.cmake ships it as a source package so applications can
# decode/encode Radiance formats without the CLI.

# Plugins may consume the engine's public API, but the reverse dependency is
# forbidden. The configure-time layer-boundary check scans plugins/,
# extensions/, and gameplay/ and enforces that one-way rule.

# JSON and TOML share one target because TOML scene/UI adapters consume the JSON
# document layer, while neither format should define a second serializer
# library. Their own subdirectories list the implementation sources.
add_subdirectory(AssetCooking)
add_subdirectory(Assets)
add_subdirectory(Scene)

add_library(zahlen_serialization STATIC)
add_subdirectory(json)
add_subdirectory(toml)

set_target_properties(zahlen_serialization PROPERTIES
    CXX_STANDARD 26
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)

target_link_libraries(zahlen_serialization PUBLIC zahlen_engine zahlen_scene)
target_include_directories(zahlen_serialization PUBLIC
    ${PROJECT_SOURCE_DIR}/plugins
)

if(COMMAND zahlen_enable_reflection)
    zahlen_enable_reflection(zahlen_serialization)
endif()
target_link_libraries(zahlen_serialization PRIVATE zahlen_warnings)

# The importer consumes the serializer; Fonts consumes both engine and
# serialization; SVG remains independently optional when resvg is unavailable.
# netpbm is header-only: it names no sources and links nothing, it only puts
# <netpbm/PpmEncoder.hpp> on the include path of whoever asks for it.
add_subdirectory(netpbm)
add_subdirectory(glTF)
add_subdirectory(BSP)
add_subdirectory(Fonts)
add_subdirectory(SVG)
if(TARGET LuaJIT)
    add_subdirectory(lua)
endif()

