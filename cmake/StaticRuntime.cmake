# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later

# cmake/StaticRuntime.cmake
#
# Target-scoped opt-in for static libstdc++/libgcc linking on Linux/ELF GNU.
# Rather than toggling a global boolean across every CMake target, callers opt
# individual targets in via zhln_apply_static_runtime(<target>) and select which
# of them link statically through ZHLN_STATIC_RUNTIME_TARGETS (for example:
# -DZHLN_STATIC_RUNTIME_TARGETS=zahlen_engine).

include_guard(GLOBAL)

set(ZHLN_STATIC_RUNTIME_TARGETS "" CACHE STRING
    "Semicolon-separated targets to link with -static-libstdc++ -static-libgcc on Linux/ELF GNU (e.g. zahlen_engine).")

# Apply -static-libstdc++ -static-libgcc to TARGET_NAME when it is listed in
# ZHLN_STATIC_RUNTIME_TARGETS, and record ZHLN_STATIC_RUNTIME=TRUE on the target
# so downstream checks (GlibcFloor, Toolchains) read the exact link state with
# no duplicated target list.
function(zhln_apply_static_runtime TARGET_NAME)
    if(NOT TARGET "${TARGET_NAME}")
        return()
    endif()
    if(NOT ZHLN_STATIC_RUNTIME_TARGETS)
        return()
    endif()
    if(NOT "${TARGET_NAME}" IN_LIST ZHLN_STATIC_RUNTIME_TARGETS)
        return()
    endif()
    if(ZHLN_USE_CUSTOM_LIBCXX)
        message(FATAL_ERROR
            "Static libstdc++/libgcc for '${TARGET_NAME}' and ZHLN_USE_CUSTOM_LIBCXX are mutually exclusive.")
    endif()
    if(NOT UNIX OR APPLE OR NOT CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        message(FATAL_ERROR
            "Static libstdc++/libgcc for '${TARGET_NAME}' is only supported on Linux/ELF with GNU g++ (libstdc++/libgcc).")
    endif()
    target_link_options("${TARGET_NAME}" PRIVATE -static-libstdc++ -static-libgcc)
    set_property(TARGET "${TARGET_NAME}" PROPERTY ZHLN_STATIC_RUNTIME TRUE)
endfunction()

# Fail configure if ZHLN_STATIC_RUNTIME_TARGETS names a target that does not
# exist or did not opt in via zhln_apply_static_runtime().
function(zhln_validate_static_runtime_targets)
    foreach(_sr_target IN LISTS ZHLN_STATIC_RUNTIME_TARGETS)
        if(NOT TARGET "${_sr_target}")
            message(FATAL_ERROR
                "ZHLN_STATIC_RUNTIME_TARGETS names unknown target '${_sr_target}'.")
        endif()
        get_target_property(_sr_applied "${_sr_target}" ZHLN_STATIC_RUNTIME)
        if(NOT _sr_applied)
            message(FATAL_ERROR
                "ZHLN_STATIC_RUNTIME_TARGETS names '${_sr_target}', which does not call zhln_apply_static_runtime().")
        endif()
    endforeach()
endfunction()
