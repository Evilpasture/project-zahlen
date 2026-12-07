# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later
add_library(zahlen_editor_session STATIC EditorSession.cpp)
set_target_properties(zahlen_editor_session PROPERTIES CXX_STANDARD 26 CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)
# The session opens files through the host's provider
# (app/include/Zahlen/HostAssets.hpp), which reaches the archive's own headers,
# so the archive is named here too.
target_link_libraries(zahlen_editor_session PUBLIC zahlen_application zahlen_editor zahlen_freecam
    zahlen_scene_documents zahlen_filesystem)
target_include_directories(zahlen_editor_session PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(zahlen_editor_session PRIVATE zahlen_warnings)
zahlen_enable_reflection(zahlen_editor_session)
add_executable(zahlen_world_editor main.cpp)
set_target_properties(zahlen_world_editor PROPERTIES CXX_STANDARD 26 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF OUTPUT_NAME "zahlen-editor")
target_link_libraries(zahlen_world_editor PRIVATE zahlen_editor_session zahlen_assets zahlen_fallback_scene zahlen_warnings)
zahlen_set_bin_output(zahlen_world_editor)
zahlen_add_runtime_dlls(zahlen_world_editor)
add_dependencies(zahlen_world_editor link_resources)
zahlen_enable_reflection(zahlen_world_editor)
if(USE_SANITIZERS)
    zahlen_install_sanitizer_runtime(zahlen_world_editor)
endif()
