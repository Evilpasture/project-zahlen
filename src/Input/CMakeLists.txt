# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later

add_library(zahlen_input OBJECT
    DeviceRouter.cpp
    Haptics.cpp
    ActionMap.cpp
    ActionEvaluator.cpp
    BindingCapture.cpp
    BindingCodec.cpp
    InputContext.cpp
)
set_target_properties(zahlen_input PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_STANDARD 26
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_include_directories(zahlen_input
    PUBLIC
        ${PROJECT_SOURCE_DIR}/include
    PRIVATE
        ${PROJECT_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR}
)

target_compile_options(zahlen_input PRIVATE -fno-exceptions -fno-rtti)
target_link_libraries(zahlen_input PRIVATE zahlen_warnings)
