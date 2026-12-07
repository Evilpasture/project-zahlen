# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later

# Header-only, domain-scoped client convenience helpers built strictly on top of
# the public Core/COM ABI (<Zahlen/...> belongs exclusively to libzahlen_engine.so).
# Headers are included under <Toolkit/...> (<Toolkit/ECS/...>,
# <Toolkit/Geometry/...>, <Toolkit/Graphics/...>, <Toolkit/SceneSpawn/...>,
# <Toolkit/Services/...>) so client helpers never collide with root domain paths
# or <Zahlen/...>. Engine-core targets (src/) never link zahlen_toolkit and
# cannot see toolkit/. Unlike app/include/, toolkit/ carries no host filesystem
# or CLI policy.
add_library(zahlen_toolkit INTERFACE)
add_library(Zahlen::Toolkit ALIAS zahlen_toolkit)

target_include_directories(zahlen_toolkit INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_link_libraries(zahlen_toolkit INTERFACE zahlen_engine)
