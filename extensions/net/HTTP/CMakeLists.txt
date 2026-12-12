# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later

# extensions/net/HTTP -- the libcurl-backed fetcher (zahlen_http).
#
# Deliberately its own target, and for the same reason the other
# dependency-carrying network extensions have their own target: libcurl is not
# vendored, it drags a TLS backend in with it, and a host without it must still
# keep the remaining optional targets available. This file lists its own sources, so nothing here is
# compiled twice and nothing here is compiled at all when libcurl is missing.
#
# Discovery is local to this file on purpose, the way plugins/SVG keeps resvg's
# to itself -- the question "is libcurl here?" belongs to the extension that needs
# it. Public headers are included as <HTTP/HTTP.hpp> and <HTTP/HTTPServer.hpp>.
#
# When libcurl is not found this file warns and returns: no target, no failure.
# Consumers guard on `if(TARGET zahlen_http)`, the way they guard on
# zahlen_svg. Pass -DZHLN_BUILD_HTTP=OFF to skip the search (and the warning)
# outright.

set(TARGET_NAME zahlen_http)

option(ZHLN_BUILD_HTTP "Build extensions/net/HTTP, the libcurl-backed HTTP fetcher" ON)

if(NOT ZHLN_BUILD_HTTP)
    return()
endif()

# --- libcurl discovery -----------------------------------------------------
# Three spellings, tried in order:
#
#   1. find_package(CURL), which on a modern CMake prefers libcurl's own
#      config package (vcpkg, a hand-installed prefix) and otherwise falls back
#      to the FindCURL module -- that is what sees a distro's libcurl4-openssl-dev
#      or Homebrew's curl, and it defines CURL::libcurl either way
#   2. pkg-config (libcurl.pc), for a prefix the module cannot see
#   3. a bare header + library pair named with -DCURL_ROOT=/path/to/prefix or
#      $CURL_ROOT
#
# None of them is REQUIRED. A miss costs a warning, not a configure error.

set(ZHLN_HTTP_TARGET "")
set(ZHLN_HTTP_ORIGIN "")
set(ZHLN_HTTP_VERSION "")
set(ZHLN_HTTP_STATIC FALSE)

find_path(
    _ZHLN_PROBE_CURL_H
    NAMES curl/curl.h
    HINTS "${CURL_ROOT}" ENV CURL_ROOT /opt/homebrew/opt/curl /usr/local/opt/curl
    PATH_SUFFIXES include
    QUIET)
if(_ZHLN_PROBE_CURL_H)
    find_package(CURL QUIET)

    if(CURL_FOUND AND TARGET CURL::libcurl)
        set(ZHLN_HTTP_TARGET CURL::libcurl)
        set(ZHLN_HTTP_ORIGIN "find_package(CURL)")
        if(CURL_VERSION_STRING)
            set(ZHLN_HTTP_VERSION "${CURL_VERSION_STRING}")
        endif()
    endif()

    if(NOT ZHLN_HTTP_TARGET)
        find_package(PkgConfig QUIET)
        if(PKG_CONFIG_FOUND)
            # QUIET, not REQUIRED: pkg-config is only the first discovery step
            # here; a missing entry falls through to find_package(CURL) instead
            # of failing.
            pkg_check_modules(ZHLN_LIBCURL QUIET IMPORTED_TARGET libcurl)
            if(ZHLN_LIBCURL_FOUND AND TARGET PkgConfig::ZHLN_LIBCURL)
                set(ZHLN_HTTP_TARGET PkgConfig::ZHLN_LIBCURL)
                set(ZHLN_HTTP_ORIGIN "pkg-config libcurl")
                if(ZHLN_LIBCURL_VERSION)
                    set(ZHLN_HTTP_VERSION "${ZHLN_LIBCURL_VERSION}")
                endif()
            endif()
        endif()
    endif()

    # Neither name is initialised here, and that is deliberate: find_path and
    # find_library write CACHE entries, and a normal variable of the same name set
    # beforehand would shadow the result -- the classic way a library that was found
    # reads back as empty.
    if(NOT ZHLN_HTTP_TARGET)
        find_path(ZHLN_HTTP_BARE_INCLUDE_DIR
            NAMES curl/curl.h
            HINTS "${CURL_ROOT}" ENV CURL_ROOT
            PATH_SUFFIXES include
        )
        find_library(ZHLN_HTTP_BARE_LIBRARY
            NAMES curl libcurl libcurl_imp
            HINTS "${CURL_ROOT}" ENV CURL_ROOT
            PATH_SUFFIXES lib lib64
        )

        if(ZHLN_HTTP_BARE_INCLUDE_DIR AND ZHLN_HTTP_BARE_LIBRARY)
            add_library(ZHLN::curl INTERFACE IMPORTED)
            set_target_properties(ZHLN::curl PROPERTIES
                INTERFACE_LINK_LIBRARIES "${ZHLN_HTTP_BARE_LIBRARY}"
                INTERFACE_INCLUDE_DIRECTORIES "${ZHLN_HTTP_BARE_INCLUDE_DIR}"
            )
            set(ZHLN_HTTP_TARGET ZHLN::curl)
            set(ZHLN_HTTP_ORIGIN "${ZHLN_HTTP_BARE_LIBRARY}")
        endif()
    endif()
else()
    unset(_ZHLN_PROBE_CURL_H CACHE)
endif()

if(NOT ZHLN_HTTP_TARGET)
    message(WARNING
        "extensions/net/HTTP: libcurl was not found, so zahlen_http will not be built "
        "and <HTTP/HTTP.hpp> will not exist for consumers. Install libcurl with "
        "its development headers (Debian and Ubuntu: `libcurl4-openssl-dev`; "
        "Fedora: `libcurl-devel`; Arch: `curl`; Homebrew: `curl`; vcpkg: "
        "`curl`), or point CMake at an existing prefix with "
        "-DCURL_ROOT=/path/to/prefix. Other targets remain unaffected. "
        "Pass -DZHLN_BUILD_HTTP=OFF to silence this.")
    return()
endif()

# --- version floor ---------------------------------------------------------
# HTTP.cpp is written against libcurl 7.69 and says so with an #error of its
# own; reading curlver.h costs nothing and turns a wall of compiler errors into
# one line here. 7.69 is where code 8 stopped being FTP-specific and got the
# CURLE_WEIRD_SERVER_REPLY name MapCURLError uses.
#
# Best effort: a target that hides its include directory leaves the version
# unknown, and an unknown version is allowed through for the compiler to judge.
set(ZHLN_HTTP_MINIMUM_VERSION "7.69")

set(ZHLN_HTTP_HEADER_HINTS "${CURL_ROOT}")
get_target_property(ZHLN_HTTP_TARGET_INCLUDE_DIRS ${ZHLN_HTTP_TARGET} INTERFACE_INCLUDE_DIRECTORIES)
if(ZHLN_HTTP_TARGET_INCLUDE_DIRS)
    list(APPEND ZHLN_HTTP_HEADER_HINTS ${ZHLN_HTTP_TARGET_INCLUDE_DIRS})
endif()
if(ZHLN_LIBCURL_INCLUDE_DIRS)
    list(APPEND ZHLN_HTTP_HEADER_HINTS ${ZHLN_LIBCURL_INCLUDE_DIRS})
endif()

find_path(ZHLN_HTTP_HEADER_DIR
    NAMES curl/curlver.h
    HINTS ${ZHLN_HTTP_HEADER_HINTS} ENV CURL_ROOT
    PATH_SUFFIXES include
)

set(ZHLN_HTTP_CURLVER "")
foreach(ZHLN_HTTP_CANDIDATE_DIR IN LISTS ZHLN_HTTP_HEADER_DIR)
    if(EXISTS "${ZHLN_HTTP_CANDIDATE_DIR}/curl/curlver.h")
        set(ZHLN_HTTP_CURLVER "${ZHLN_HTTP_CANDIDATE_DIR}/curl/curlver.h")
        break()
    endif()
endforeach()

if(ZHLN_HTTP_CURLVER)
    file(STRINGS "${ZHLN_HTTP_CURLVER}" ZHLN_HTTP_VERSION_LINES REGEX "^#define LIBCURL_VERSION ")
    foreach(ZHLN_HTTP_LINE IN LISTS ZHLN_HTTP_VERSION_LINES)
        # Only the numeric part: a master checkout writes "8.16.0-DEV", and a
        # suffix would take the VERSION_LESS below out of its depth.
        if(ZHLN_HTTP_LINE MATCHES "^#define LIBCURL_VERSION[ \t]+\"([0-9]+\\.[0-9]+(\\.[0-9]+)?)")
            set(ZHLN_HTTP_VERSION "${CMAKE_MATCH_1}")
            break()
        endif()
    endforeach()
endif()

if(NOT ZHLN_HTTP_VERSION STREQUAL "" AND ZHLN_HTTP_VERSION VERSION_LESS ZHLN_HTTP_MINIMUM_VERSION)
    message(WARNING
        "extensions/net/HTTP: found libcurl ${ZHLN_HTTP_VERSION} (${ZHLN_HTTP_ORIGIN}), "
        "but ${ZHLN_HTTP_MINIMUM_VERSION} is the oldest release HTTP.cpp is "
        "written against, so zahlen_http will not be built. Upgrade libcurl, or "
        "pass -DZHLN_BUILD_HTTP=OFF to silence this.")
    return()
endif()

# --- target ----------------------------------------------------------------

# Two sources: the client, and the loopback server tests point it at. The server
# is part of this target rather than one of its own because it exists to test a
# fetcher -- with no libcurl there is no fetcher to point it at, and this file
# has already returned by then.
add_library(${TARGET_NAME} STATIC
    HTTP.cpp
    HTTPServer.cpp
)

set_target_properties(${TARGET_NAME} PROPERTIES
    CXX_STANDARD 26
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)

# The engine is a public dependency, Core's private error model is not: HTTP
# answers in its own HTTP::Error (HTTPTypes.hpp), and HTTP.hpp includes no header
# from the build-only src/ root, so a consumer needs the public include path and
# nothing else. zahlen_socket is public because HTTP.hpp names Socket types.
target_link_libraries(${TARGET_NAME} PUBLIC
    zahlen_headers
    zahlen_socket
)

# libcurl stays PRIVATE, the way resvg does in plugins/SVG and simdjson does in
# plugins/json: HTTP.hpp names no curl type and includes no curl header, so
# neither the include path nor the library can leak into a consumer, and a
# libcurl upgrade recompiles this one file.
target_link_libraries(${TARGET_NAME} PRIVATE
    ${ZHLN_HTTP_TARGET}
)

# A static libcurl -- the .a of a bare prefix, or a Windows libcurl.lib -- needs
# two things a shared one has already settled inside itself: the CURL_STATICLIB
# define, without which curl.h spells every entry point __declspec(dllimport)
# and the link fails, and the threading library.
get_target_property(ZHLN_HTTP_LINKED ${ZHLN_HTTP_TARGET} INTERFACE_LINK_LIBRARIES)
#
# A Windows import library is a .lib too, so the file name alone cannot answer
# this question: `curl.lib`, `libcurl.lib` and `libcurl_imp.lib` are all the
# *import stub* for curl.dll when curl is built shared, and setting CURL_STATICLIB
# on one of those makes curl.h declare every entry point without
# __declspec(dllimport) -- the headers and the DLL then disagree about the
# calling convention and the link fails, or worse, succeeds against the wrong
# symbol. Ask the imported target what it is instead:
#
#   TYPE                       SHARED_LIBRARY is decisive on its own.
#   IMPORTED_IMPLIB            set for a DLL's stub.
#   IMPORTED_IMPLIB_<CONFIG>   where a config package actually puts it.
#
# The third is not optional: curl's own curl-config.cmake (and FindCURL when it
# routes through it) sets TYPE to SHARED_LIBRARY and populates
# IMPORTED_IMPLIB_RELEASE / _DEBUG / _NOCONFIG, leaving the bare property unset
# -- so a check that read only the bare one answered "not a stub" for a target
# that plainly was one.
#
# On Unix the check stays a file-name test, because CMake does not model the
# distinction the same way: a bare `find_library` result really is either the
# .a or the .so, and the extension is the fact.
set(_zhln_http_is_imported_stub FALSE)
if(TARGET ${ZHLN_HTTP_TARGET})
    get_target_property(_zhln_http_type ${ZHLN_HTTP_TARGET} TYPE)
    if(_zhln_http_type STREQUAL "SHARED_LIBRARY")
        set(_zhln_http_is_imported_stub TRUE)
    else()
        get_target_property(_zhln_http_implib ${ZHLN_HTTP_TARGET} IMPORTED_IMPLIB)
        if(_zhln_http_implib)
            set(_zhln_http_is_imported_stub TRUE)
        else()
            get_target_property(_zhln_http_cfgs ${ZHLN_HTTP_TARGET} IMPORTED_CONFIGURATIONS)
            foreach(_zhln_cfg IN LISTS _zhln_http_cfgs)
                string(TOUPPER "${_zhln_cfg}" _zhln_cfg_upper)
                get_target_property(_zhln_http_implib ${ZHLN_HTTP_TARGET}
                                    "IMPORTED_IMPLIB_${_zhln_cfg_upper}")
                if(_zhln_http_implib)
                    set(_zhln_http_is_imported_stub TRUE)
                    break()
                endif()
            endforeach()
        endif()
    endif()
endif()

if(_zhln_http_is_imported_stub)
    set(ZHLN_HTTP_STATIC FALSE)
elseif(WIN32)
    # No imported stub: on Windows that leaves a static curl, whose archive is
    # curl.lib / libcurl.lib -- or, under MinGW, libcurl.a. The .a case has to be
    # handled HERE and not by the Unix branch below, because this elseif is
    # taken first on every Windows host: a MinGW static build used to fall in
    # here, fail the .lib test, and leave the function without ever reaching the
    # branch that recognizes it. (`libcurl.dll.a` is the MinGW import stub and
    # must not match, which is why the .a pattern is anchored and excludes it.)
    if(ZHLN_HTTP_BARE_LIBRARY AND ZHLN_HTTP_BARE_LIBRARY MATCHES "\\.([Ll][Ii][Bb]|[Aa])$"
       AND NOT ZHLN_HTTP_BARE_LIBRARY MATCHES "\\.dll\\.a$")
        set(ZHLN_HTTP_STATIC TRUE)
    elseif(ZHLN_HTTP_LINKED)
        foreach(ZHLN_HTTP_LINKED_ENTRY IN LISTS ZHLN_HTTP_LINKED)
            if(ZHLN_HTTP_LINKED_ENTRY MATCHES "(lib)?curl[^/]*\\.lib$"
               OR (ZHLN_HTTP_LINKED_ENTRY MATCHES "libcurl\\.a$"
                   AND NOT ZHLN_HTTP_LINKED_ENTRY MATCHES "\\.dll\\.a$"))
                set(ZHLN_HTTP_STATIC TRUE)
            endif()
        endforeach()
    endif()
elseif(ZHLN_HTTP_BARE_LIBRARY AND NOT ZHLN_HTTP_BARE_LIBRARY MATCHES "\\.so|\\.dylib|\\.dll")
    set(ZHLN_HTTP_STATIC TRUE)
elseif(ZHLN_HTTP_LINKED)
    foreach(ZHLN_HTTP_LINKED_ENTRY IN LISTS ZHLN_HTTP_LINKED)
        if(ZHLN_HTTP_LINKED_ENTRY MATCHES "libcurl\\.a$")
            set(ZHLN_HTTP_STATIC TRUE)
        endif()
    endforeach()
endif()

if(ZHLN_HTTP_STATIC)
    target_compile_definitions(${TARGET_NAME} PRIVATE CURL_STATICLIB)
    find_package(Threads QUIET)
    if(TARGET Threads::Threads)
        target_link_libraries(${TARGET_NAME} PRIVATE Threads::Threads)
    elseif(UNIX)
        target_link_libraries(${TARGET_NAME} PRIVATE pthread)
    endif()
    if(UNIX)
        target_link_libraries(${TARGET_NAME} PRIVATE
            ${CMAKE_DL_LIBS}
            m
        )
    endif()
endif()

# Public headers are included as <HTTP/HTTP.hpp> and <HTTP/HTTPServer.hpp>, so
# the network I/O include root is the only path this target publishes. Neither names
# a curl type, and HTTPServer.hpp names no platform socket type either -- the
# sockets are HTTPServer.cpp's, the way the curl calls are HTTP.cpp's -- so this
# is everything a consumer needs to compile against the extra.
target_include_directories(${TARGET_NAME} PUBLIC
    ${PROJECT_SOURCE_DIR}/extensions/net
)

if(COMMAND zahlen_enable_reflection)
    zahlen_enable_reflection(${TARGET_NAME})
endif()

target_link_libraries(${TARGET_NAME} PRIVATE zahlen_warnings)

if(COMMAND zahlen_add_plugin)
    zahlen_add_plugin(zahlen_plugin_http http HTTPPlugin.cpp)
    target_link_libraries(zahlen_plugin_http PRIVATE ${TARGET_NAME})
endif()

# Copy the manifest beside the compiled plugin in the build tree so
# PluginManifestRegistry discovers it without an install step.
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/zahlen_plugin_http.manifest.toml
    ${CMAKE_BINARY_DIR}/lib/zahlen_plugin_http.manifest.toml
    COPYONLY
)

# Nothing links zahlen_http automatically: unlike the editor and the scripting
# runtime, no part of the composition root consumes it yet, and an unused static
# library is still a libcurl dependency at link time for whoever inherits it. A
# host that wants fetching links zahlen_http itself, guarded on TARGET.
if(ZHLN_HTTP_VERSION STREQUAL "")
    message(STATUS "extensions/net/HTTP: building zahlen_http against libcurl (${ZHLN_HTTP_ORIGIN}), version not reported.")
else()
    message(STATUS "extensions/net/HTTP: building zahlen_http against libcurl ${ZHLN_HTTP_VERSION} (${ZHLN_HTTP_ORIGIN}).")
endif()
