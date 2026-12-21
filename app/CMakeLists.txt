# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later

# Shared process, CLI, signal, and frame-pacing utilities used by ZHLN::App
# and standalone tools, independent of optional UI and gameplay targets.
# ParseEngineConfig lives in HostRunnerCLI.cpp so callers that only reference
# ProcessScope or FramePacer do not pull CommandLine.cpp out of the archive.
add_library(zahlen_host_runner STATIC
    HostRunner.cpp
    HostRunnerCLI.cpp
)
set_target_properties(zahlen_host_runner PROPERTIES
    CXX_STANDARD 26
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)
target_link_libraries(zahlen_host_runner
    PUBLIC zahlen_engine zahlen_command_line
    PRIVATE zahlen_signal zahlen_warnings
)
if(WIN32)
    target_sources(zahlen_host_runner PRIVATE PlatformDialogWin32.cpp)
    target_link_libraries(zahlen_host_runner PRIVATE user32)
elseif(APPLE)
    target_sources(zahlen_host_runner PRIVATE PlatformDialogMac.cpp)
    target_link_libraries(zahlen_host_runner PRIVATE "-framework CoreFoundation")
elseif(UNIX)
    target_sources(zahlen_host_runner PRIVATE PlatformDialogUnix.cpp)
else()
    target_sources(zahlen_host_runner PRIVATE PlatformDialogNull.cpp)
endif()
target_include_directories(zahlen_host_runner
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
)
zahlen_enable_reflection(zahlen_host_runner)

# Unified COM application host: ships in both full and core-only builds with
# built-in --frames, --capture, and dynamic COM::IAppLayer --plugin loading,
# without pulling in immediate-mode UI or optional gameplay archives.
# CLI parsing (ApplicationCLI.cpp) and LoadPlugin/manifest discovery
# (ApplicationPlugins.cpp) live in separate translation units so binaries that
# only call App::Run()/App::Main() without arguments do not link CLI,
# screenshot capture, or manifest registry objects out of the static archives.
add_library(zahlen_application STATIC
    Application.cpp
    ApplicationCLI.cpp
    ApplicationPlugins.cpp
    PluginManifest.cpp
    PluginManifestGraph.cpp
    PluginManifestRegistry.cpp
)
set_target_properties(zahlen_application PROPERTIES
    CXX_STANDARD 26
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)
# The archive that opens files is the host's now: libzahlen_engine exports no
# ZHLN::FS symbol, so a host that mounts a pak links zahlen_filesystem itself.
# zahlen_filesystem is PUBLIC because app/include/App/HostAssets.hpp is where
# the host's provider lives: whoever includes it needs the archive's headers, and
# the engine SDK no longer carries them.
target_link_libraries(zahlen_application
    PUBLIC zahlen_engine zahlen_command_line zahlen_filesystem
    PRIVATE zahlen_host_runner zahlen_screenshot zahlen_shared_library zahlen_warnings
)
target_include_directories(zahlen_application
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
)
zahlen_enable_reflection(zahlen_application)
if(TARGET zahlen_plugin_assets)
    # Build-order only: App requires and dynamically loads "assets" on boot
    # without linking zahlen_assets into host binaries.
    add_dependencies(zahlen_application zahlen_plugin_assets)
endif()

# Concrete executables and application-specific helpers (such as ProjectLight/)
# live under app/exec/ rather than alongside the reusable host libraries above.
add_subdirectory(exec)
