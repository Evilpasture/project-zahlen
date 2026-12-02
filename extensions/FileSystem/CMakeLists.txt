# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later

# extensions/FileSystem -- host filesystem policy: the pak format, the mount
# table, the directory index, the runtime install layout, the VFS.
#
# This is an extension, not core. `src/` is the engine's own tree: everything
# there is compiled into libzahlen_engine.so and nothing there is installed.
# Deciding where bytes live is host policy, so it belongs in the layer that is
# written *against* core and ships as a source package (extensions/FileSystem,
# component FileSystem) exactly like extensions/Signal or extensions/Image.
#
# The engine itself has no I/O at all: a host's COM::IAssetFileProvider
# (app/include/Zahlen/HostAssets.hpp) opens the bytes and hands the engine
# decoded results. The archive is linked by whoever actually reads files -- the
# host binaries, and the plugins that understand an asset format -- and never by
# libzahlen_engine.
#
# Consequences of living outside the DSO:
#   * the declarations here carry no ZHLN_API, so configure/check_engine_exports.py's
#     parity rule does not apply to them and nothing here appears in
#     cmake/zahlen_engine.map;
#   * the objects live in a STATIC archive instead of an OBJECT library, because
#     nothing here is exported from a shared object any more -- a plugin that
#     links it still gets -Wl,--exclude-libs,ALL from zahlen_add_plugin(), which
#     keeps VirtualFileSystem and MappedFile out of the plugin's own .dynsym.
#
# Headers are included as <FileSystem/Paths.hpp>, <FileSystem/VFS.hpp>,
# <FileSystem/PakWriter.hpp>, <FileSystem/MappedFile.hpp>,
# <FileSystem/FileWatcher.hpp>, and <FileSystem/FileSystem.hpp> -- the same flat
# per-extension spelling as <Signal/...> and <Image/...>, and deliberately not
# <Zahlen/FileSystem/...>: include/Zahlen/ is the engine SDK, and nothing here
# is part of it.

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

# The headers live with the archive and are installed at include/FileSystem/ --
# a sibling of include/Signal/, never a folder under include/Zahlen/. A target
# that includes <FileSystem/...> resolves it by linking this library, which
# publishes ${PROJECT_SOURCE_DIR}/extensions (or, installed, include/).
target_include_directories(zahlen_filesystem
    PUBLIC
        ${PROJECT_SOURCE_DIR}/include
        ${PROJECT_SOURCE_DIR}/extensions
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
