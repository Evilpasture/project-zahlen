# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later

# ProjectLight is application policy, not a reusable gameplay construct: the
# stable-ID Instance tree, its Lua bindings, and the native client that speaks
# the existing Python server protocol exist for one shipped client and nothing
# else composes them. They therefore live beside the host that runs them rather
# than in gameplay/, which stays reserved for generalized domain systems.
#
# The pieces share a home, but not an implementation graph: DataModel owns the
# canonical Instance tree; the native client adapts the server protocol and
# depends on engine extensions.
add_subdirectory(DataModel)
add_subdirectory(ProjectLightClient)

if(TARGET zahlen_lua)
    add_subdirectory(LuaBindings)
endif()

# The optional client uses App's CLI, process and frame lifecycle, but keeps a
# separate executable. Registered only when the optional client (zlib +
# CharacterController + Camera) was configured, and after zahlen_application
# exists: app/exec/CMakeLists.txt adds this directory after app/CMakeLists.txt
# defines zahlen_application.
if(TARGET zahlen_project_light_client)
    add_executable(zahlen_project_light_app EXCLUDE_FROM_ALL ProjectLightClientMain.cpp)
    set_target_properties(zahlen_project_light_app PROPERTIES
        CXX_STANDARD 26
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
        OUTPUT_NAME "project-light-client"
    )
    zahlen_set_bin_output(zahlen_project_light_app)
    # zahlen_application is PUBLIC zahlen_engine, which publishes core COM usage
    # requirements through zahlen_jolt_headers.
    target_link_libraries(zahlen_project_light_app PRIVATE
        zahlen_application
        zahlen_project_light_client
        zahlen_character_controller
        zahlen_camera
        zahlen_warnings
    )
    add_dependencies(zahlen_project_light_app link_resources)
    zahlen_add_runtime_dlls(zahlen_project_light_app)
    zahlen_enable_reflection(zahlen_project_light_app)
    if(USE_SANITIZERS)
        zahlen_install_sanitizer_runtime(zahlen_project_light_app)
    endif()
endif()
