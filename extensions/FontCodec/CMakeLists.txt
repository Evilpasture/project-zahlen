# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later

# extensions/FontCodec -- the cooked 'FNT0' `.zfont` container codec
# (zahlen_font_codec).
#
# Mirrors the VFS's PakFormat.hpp: the packed binary wire layout
# (`FontFormat.hpp`) is strictly private to `FontCodec.cpp`. Callers only exchange
# `GUI::BakedFontAsset` values and raw byte spans through `EncodeCookedFont` and
# `DecodeCookedFont`.
#
# Kept separate from `zahlen_ui` so `plugins/AssetCooking` (and `zcook` / core
# test builds with `ZHLN_BUILD_EXTRAS=OFF`) can emit `.zfont` containers without
# pulling in Clay or the UI runtime, and `zahlen_ui` can decode `DefaultFont.zfont`
# without pulling in `stb_truetype` or `zahlen_asset_cooking`.
#
# Public header is reached as <FontCodec/FontCodec.hpp>.

add_library(zahlen_font_codec STATIC
    FontCodec.cpp
)

set_target_properties(zahlen_font_codec PROPERTIES
    CXX_STANDARD 26
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)

target_link_libraries(zahlen_font_codec
    PUBLIC zahlen_headers
    PRIVATE zahlen_warnings
)

target_include_directories(zahlen_font_codec
    PUBLIC ${PROJECT_SOURCE_DIR}/extensions
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}
)

if(COMMAND zahlen_enable_reflection)
    zahlen_enable_reflection(zahlen_font_codec)
endif()
