# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later

# Declare a dynamically loadable COM::IPlugin shared library linked against
# libzahlen_engine, exporting ZHLN::COM::CreatePlugin and its ABI witness strictly
# via compiler visibility attributes (ZHLN_EXPORT) and --exclude-libs,ALL.
function(zahlen_add_plugin TARGET_NAME PLUGIN_NAME)
    add_library(${TARGET_NAME} SHARED ${ARGN})
    set_target_properties(${TARGET_NAME} PROPERTIES
        CXX_STANDARD 26
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
        POSITION_INDEPENDENT_CODE ON
        C_VISIBILITY_PRESET hidden
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
        OUTPUT_NAME "zahlen_plugin_${PLUGIN_NAME}"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    foreach(_cfg IN ITEMS DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
        set_target_properties(${TARGET_NAME} PROPERTIES
            LIBRARY_OUTPUT_DIRECTORY_${_cfg} "${CMAKE_BINARY_DIR}/lib"
            RUNTIME_OUTPUT_DIRECTORY_${_cfg} "${CMAKE_BINARY_DIR}/bin"
        )
    endforeach()
    target_link_libraries(${TARGET_NAME} PRIVATE zahlen_engine zahlen_warnings)
    # Plugins do not call zhln_apply_static_runtime() and stay dynamically
    # linked against the consumer's C++26 libstdc++/libgcc_s so a
    # plugin-heavy build does not duplicate the runtime in every .so.
    if(MINGW OR (UNIX AND NOT APPLE))
        target_link_options(${TARGET_NAME} PRIVATE "LINKER:--exclude-libs,ALL")
    endif()
    if(COMMAND zahlen_enable_reflection)
        zahlen_enable_reflection(${TARGET_NAME})
    endif()
    if(USE_SANITIZERS AND COMMAND zahlen_install_sanitizer_runtime)
        zahlen_install_sanitizer_runtime(${TARGET_NAME})
    endif()
endfunction()
