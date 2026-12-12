# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later

# extensions/net/Network -- ZHLN.Wire and the replication layer on top of it
# (zahlen_network).
#
# The isolation this target exists for: Wire is a dependency-free binary
# serializer, and the two consumers that import ZHLN.Network
# (tests/extras/TestNetworkWire.cpp) need no renderer and no simdjson to build.
# Folding Network into a monolithic optional-layer target made that untrue -- pulling in
# ZHLN.Network meant pulling in every other domain's dependencies with it.
#
# ZHLN.Network does `export import ZHLN.Wire;`, so both interfaces belong to
# one target: a re-export is a module-graph edge CMake has to see inside a
# single CXX_MODULES file set to order the BMIs correctly.
#
# The stack serializes through ZHLN.Wire (C++26 reflection + std::expected, see
# Wire.cppm): no msgpack, no zlib, and -- critically -- no per-file -fexceptions
# overrides. Mixed exception dialects between a module interface and its
# importers make GCC reject the compiled BMI ("language dialect differs"); every
# unit of ZHLN.* builds -fno-exceptions.
#
# Public headers and module interfaces are reached as <Network/...>.

set(TARGET_NAME zahlen_network)

# Module interface units, named.
set(ZHLN_NETWORK_MODULES
    Network.cppm
    Wire.cppm
)

# The ordinary translation units of this target, named.
set(ZHLN_NETWORK_SOURCES
    NetworkClient.cpp
    NetworkReplicator.cpp
    ReplicationLayer.cpp
    Wire.cpp
)

add_library(${TARGET_NAME} STATIC)

set_target_properties(${TARGET_NAME} PROPERTIES
    CXX_STANDARD 26
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    CXX_SCAN_FOR_MODULES ON
    POSITION_INDEPENDENT_CODE ON
)

set_source_files_properties(${ZHLN_NETWORK_MODULES} PROPERTIES SKIP_PRECOMPILE_HEADERS ON)

target_sources(${TARGET_NAME}
    PUBLIC
        FILE_SET CXX_MODULES
        TYPE CXX_MODULES
        BASE_DIRS ${PROJECT_SOURCE_DIR}/extensions/net
        FILES ${ZHLN_NETWORK_MODULES}
)

target_sources(${TARGET_NAME} PRIVATE ${ZHLN_NETWORK_SOURCES})

# The engine is a public dependency: Wire.cppm's global module fragment includes
# <Zahlen/Core/Reflection.hpp> and bakes field names into the schema, and
# NetworkReplicator.cpp walks the ECS. ReplicationLayer.cpp is a ZHLN.Network
# module implementation unit: Net::Layer is declared by the module interface,
# so its members cannot be defined from an importing global-module TU. Wire
# answers in its own Wire::Error, so nothing here needs Core's private error
# model or the build-only src/ root.
target_link_libraries(${TARGET_NAME} PUBLIC
    zahlen_engine
)

target_include_directories(${TARGET_NAME} PUBLIC
    ${PROJECT_SOURCE_DIR}/extensions/net
)

# This is the one extra that reflects directly: Wire.cppm reads the field list
# of every aggregate it is handed and bakes field names and annotations into the
# schema at compile time. It also includes <Zahlen/Engine/Components.hpp>, whose
# layout depends on the same flags.
if(COMMAND zahlen_enable_reflection)
    zahlen_enable_reflection(${TARGET_NAME})
endif()

target_link_libraries(${TARGET_NAME} PRIVATE
    zahlen_warnings
    zahlen_socket
)
