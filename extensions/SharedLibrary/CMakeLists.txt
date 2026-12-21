# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later

# extensions/SharedLibrary -- OS-neutral dynamic shared library loader.
#
# Built unconditionally (alongside Signal, CommandLine, Screenshot, FontCodec)
# so App, extensions (e.g. Benchmark/Viewer NVML probe), utils, and tests all
# share one dlopen/LoadLibrary wrapper without inverting the layer DAG or
# exporting OS-loader symbols from libzahlen_engine.so.
# Public header is included as <SharedLibrary/SharedLibrary.hpp>.

if(TARGET zahlen_shared_library)
    return()
endif()

set(TARGET_NAME zahlen_shared_library)

add_library(${TARGET_NAME} STATIC
    SharedLibrary.cpp
)
if(WIN32)
    target_sources(${TARGET_NAME} PRIVATE SharedLibraryWin32.cpp)
else()
    target_sources(${TARGET_NAME} PRIVATE SharedLibraryPOSIX.cpp)
    if(CMAKE_DL_LIBS)
        target_link_libraries(${TARGET_NAME} PRIVATE ${CMAKE_DL_LIBS})
    endif()
endif()

set_target_properties(${TARGET_NAME} PROPERTIES
    CXX_STANDARD 26
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)

target_include_directories(${TARGET_NAME} PUBLIC
    ${PROJECT_SOURCE_DIR}/extensions
    ${PROJECT_SOURCE_DIR}/include
)

target_link_libraries(${TARGET_NAME} PUBLIC zahlen_headers)

if(COMMAND zahlen_enable_reflection)
    zahlen_enable_reflection(${TARGET_NAME})
endif()

if(TARGET zahlen_warnings)
    target_link_libraries(${TARGET_NAME} PRIVATE zahlen_warnings)
endif()
