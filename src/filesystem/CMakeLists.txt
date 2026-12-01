# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later


# A host library, not an engine one.
#
# Everything here decides where bytes live and how a path resolves: the pak
# format, the mount table, the directory index, the runtime install layout. That
# is host policy, so the archive is linked by whoever actually reads files -- the
# host binaries and the plugins that understand an asset format -- and never by
# libzahlen_engine, which has no I/O of its own at all: a host's
# COM::IAssetFileProvider (app/include/Zahlen/HostAssets.hpp) opens the bytes and
# hands the engine decoded results.
#
# Consequences of leaving the DSO:
#   * the declarations in src/filesystem/include/Zahlen/FileSystem/ carry no ZHLN_API, so
#     configure/check_engine_exports.py's parity rule does not apply to them and
#     nothing here appears in cmake/zahlen_engine.map;
#   * the objects live in a STATIC archive instead of an OBJECT library, because
#     nothing here is exported from a shared object any more -- a plugin that
#     links it still gets -Wl,--exclude-libs,ALL from zahlen_add_plugin(), which
#     keeps VirtualFileSystem and MappedFile out of the plugin's own .dynsym.
add_library(zahlen_filesystem STATIC
    FileSystemWatcher.cpp
    RuntimePaths.cpp
    VirtualFileSystem.cpp
    PakWriter.cpp
    MappedFile.cpp
)

set_target_properties(zahlen_filesystem PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_STANDARD 26
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

# The headers live with the archive, not in the engine SDK: `include/Zahlen/`
# must contain no FileSystem/ folder, so a target that includes
# <Zahlen/FileSystem/...> can only resolve it by linking this library.
target_include_directories(zahlen_filesystem
    PUBLIC
        ${PROJECT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE
        ${PROJECT_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR}
)
target_link_libraries(zahlen_filesystem
    PRIVATE
        zahlen_warnings
)

if(DEFINED ZSTD_LIBRARY)
    target_link_libraries(zahlen_filesystem PRIVATE ${ZSTD_LIBRARY})
else()
    find_package(ZSTD QUIET)
    if(ZSTD_FOUND)
        target_link_libraries(zahlen_filesystem PRIVATE ZSTD::ZSTD)
    endif()
endif()

target_compile_options(zahlen_filesystem PRIVATE -fno-exceptions -fno-rtti)
