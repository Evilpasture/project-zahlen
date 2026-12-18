# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later

# app/exec -- executable entrypoints and application-specific code.
#
# Everything in app/ above this directory is the reusable host SDK
# (`zahlen_host_runner`, `zahlen_application`, and `app/include/App/`). All
# runnable binaries and single-client helpers (such as `ProjectLight/`) live
# here so the distinction between reusable host libraries and concrete
# executables stays obvious in the tree.

# --- Core shipping executables ----------------------------------------------

# Default sandbox executable and minimal cube host. Both drive
# libzahlen_engine through the unified ZHLN::App host without linking
# immediate-mode UI or optional gameplay archives.
add_executable(zahlen main.cpp)
# The engine's DLL is written next to it; Jolt's is not, and PE has no rpath to
# find it with. This is the binary a person runs, so the DLLs go beside it.
zahlen_add_runtime_dlls(zahlen)
set_target_properties(zahlen PROPERTIES
    CXX_STANDARD 26
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)
zahlen_set_bin_output(zahlen)
target_link_libraries(zahlen PRIVATE zahlen_application zahlen_warnings)
add_dependencies(zahlen link_resources link_config link_scripts)
if(TARGET zahlen_plugin_freecam)
    # Build-order only: zahlen never links or includes FreeCam, and still runs
    # cleanly if libzahlen_plugin_freecam is removed at runtime.
    add_dependencies(zahlen zahlen_plugin_freecam)
endif()
zahlen_enable_reflection(zahlen)
if(USE_SANITIZERS)
    zahlen_install_sanitizer_runtime(zahlen)
endif()

add_executable(zahlen_cube Cube.cpp)
zahlen_add_runtime_dlls(zahlen_cube)
set_target_properties(zahlen_cube PROPERTIES
    CXX_STANDARD 26
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)
zahlen_set_bin_output(zahlen_cube)
target_link_libraries(zahlen_cube PRIVATE zahlen_application zahlen_warnings)
zahlen_enable_reflection(zahlen_cube)

# --- Optional executables ---------------------------------------------------

# Build the UI-document editor only when its UI schema, widget, TOML
# serializer, and baked-font targets are all present (zero #ifdefs in source).
if(ZHLN_BUILD_EXTRAS)
    if(TARGET zahlen_ui_schema AND TARGET zahlen_widgets AND TARGET zahlen_serialization AND TARGET zahlen_fonts)
        add_executable(zahlen_ui_editor UIEditor.cpp)
        set_target_properties(zahlen_ui_editor PROPERTIES
            CXX_STANDARD 26
            CXX_STANDARD_REQUIRED ON
            CXX_EXTENSIONS OFF
        )
        zahlen_set_bin_output(zahlen_ui_editor)
        # UIEditor.cpp also includes <FileSystem/Paths.hpp> directly.
        target_link_libraries(zahlen_ui_editor PRIVATE
            zahlen_application
            zahlen_host_runner
            zahlen_filesystem
            zahlen_ui_schema
            zahlen_widgets
            zahlen_serialization
            zahlen_fonts
            zahlen_warnings
        )
        add_dependencies(zahlen_ui_editor link_resources)
        zahlen_add_runtime_dlls(zahlen_ui_editor)
        zahlen_enable_reflection(zahlen_ui_editor)
        if(USE_SANITIZERS)
            zahlen_install_sanitizer_runtime(zahlen_ui_editor)
        endif()
    else()
        message(STATUS "Skipping zahlen_ui_editor: requires zahlen_ui_schema, zahlen_widgets, zahlen_serialization, and zahlen_fonts")
    endif()
else()
    message(STATUS "Skipping zahlen_ui_editor: optional UI extensions are disabled (ZHLN_BUILD_EXTRAS=OFF)")
endif()

# The Lua-driven sandbox is a separate executable that loads zahlen_plugin_lua
# across the COM boundary. The default `zahlen` host stays Lua-free in every
# configuration; CMake, not the preprocessor, decides which binaries exist.
if(TARGET zahlen_plugin_lua)
    add_executable(zahlen_lua_sandbox LuaSandboxMain.cpp)
    set_target_properties(zahlen_lua_sandbox PROPERTIES
        CXX_STANDARD 26
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
        OUTPUT_NAME "zahlen-lua-sandbox"
    )
    # LuaSandboxMain.cpp also includes <FileSystem/Paths.hpp> directly.
    target_link_libraries(zahlen_lua_sandbox PRIVATE
        zahlen_application
        zahlen_filesystem
        zahlen_lua
        zahlen_warnings
    )
    target_include_directories(zahlen_lua_sandbox PRIVATE ${PROJECT_SOURCE_DIR}/plugins)
    zahlen_set_bin_output(zahlen_lua_sandbox)
    zahlen_add_runtime_dlls(zahlen_lua_sandbox)
    zahlen_enable_reflection(zahlen_lua_sandbox)
endif()

# ProjectLight is a shipped application's policy rather than a generalized
# gameplay construct, so its DataModel, Lua bindings, native client and
# entrypoint live here under app/exec/. Optional, exactly as the other optional
# layers are: nothing here exists in a core-only build.
if(ZHLN_BUILD_EXTRAS)
    add_subdirectory(ProjectLight)
endif()
