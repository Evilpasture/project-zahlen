# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later

# The private half of the Core layer: the out-of-line implementation behind
# include/Zahlen/Core/. Two things live here.
#
#  1. Core OS primitives (pages, shared library loading) have exactly one
#     platform implementation in the engine. Keep these sources explicit so
#     missing OS symbols fail cleanly rather than disappearing behind header
#     #ifdefs.
#  2. The error model the public surface no longer exposes: Error*.hpp carry
#     the self-describing ZHLN::ErrorCode (header-only .rodata descriptors, no
#     runtime registry or exported symbols), and StringID.cpp backs
#     include/Zahlen/Core/StringID.hpp.
#
# None of it is installed. src/ is a build-only include root, so in-tree
# producers spell these <core/Error.hpp> and an installed SDK cannot reach them
# at all (configure/check_public_header_purity.py enforces that).
target_sources(zahlen_engine PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/Pages.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/SharedLibrary.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/StringID.cpp
)
if(WIN32)
    target_sources(zahlen_engine PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/PagesWin32.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/SharedLibraryWin32.cpp
    )
else()
    target_sources(zahlen_engine PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/PagesPOSIX.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/SharedLibraryPOSIX.cpp
    )
    if(CMAKE_DL_LIBS)
        target_link_libraries(zahlen_engine PRIVATE ${CMAKE_DL_LIBS})
    endif()
endif()
