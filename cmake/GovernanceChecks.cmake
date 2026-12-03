# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later

# cmake/GovernanceChecks.cmake
#
# The repository's invariants, enforced at configure time by the checks in
# configure/:
#   - check_core_layer_boundary.py  (src/, include/, modules/ never consume optional layers)
#   - check_core_purity.py          (include/Zahlen/Core/ includes and defines no domain subsystem types)
#   - check_public_header_purity.py (installed include/ never includes a src/ header; the engine's
#                                    error model lives in src/core/ and src/engine/com/)
#   - check_layer_dag.py            (plugins/ and extensions/ never consume gameplay/)
#   - check_tests_public_api.py     (tests/ only consumes public headers)
#   - check_pch_purity.py           (no precompiled header force-includes src/core/ or src/engine/com/)
#   - check_test_scene_coupling.py  (render suites state their scene through the test recipe
#                                    layer, and every test file is a ztest-discovered suite;
#                                    both rules are counts of zero, with no ledger to maintain)
#   - check_subsystem_boundaries.py (src/<subsystem>/ never reaches sibling internals)
#   - check_pimpl_encapsulation.py  (no PIMPL accessors; PresentationTarget stays internal)
#   - check_reflection_boundary.py  (raw reflection tokens stay in include/Zahlen/Core/Reflection*)
#   - check_macro_governance.py     (every #define allowlisted in configure/macro_allowlist.json)
#   - check_include_governance.py   (unconditional Platform.hpp; Jolt.hpp wrapper in app layers)
#   - check_namespace_governance.py (TemplatedDetail vs allowlisted plain detail; no TU/module detail)
#   - check_com_boundary.py         (no public include/Zahlen header includes COM/, and nothing outside
#                                    src/engine/com/ does, so the two logging worlds cannot leak)
#   - check_module_linkage.py       (inline rules across module interface/implementation units)
#   - check_error_ordinals.py       (no raw ErrorCode ordinal casts outside allowlist)
#   - check_include_provenance.pl   (direct/transitive header provenance across tracked symbols)
#   - check_handle_taxonomy.py     (IDs, facades, scopes and owners stay separate; no public *Handle or *Id)
#   - check_capability_boundary.py (optional layers consume capabilities, not the engine's internal services)
#   - check_image_boundary.py      (private image codec containment; Core stays codec-free)
#   - check_engine_exports.py      (hidden visibility, --exclude-libs, ZHLN_API <-> version-script parity, DSO nm audit)
#   - check_plugin_fs_boundary.py  (plugins/ reads strictly via VFS or byte spans; no direct OS filesystem I/O)
#
# configure/run_governance_checks.py runs all checks concurrently across CPU
# cores and caches passing tree fingerprints in ${CMAKE_BINARY_DIR}/.zhln_governance_cache.json
# keyed by (path, mtime_ns, size) of every governed source, CMake file, checker,
# and allowlist (set ZHLN_GOVERNANCE_CACHE=0 to force a full uncached sweep).
#
# Python is optional (`ZHLN_HAS_PYTHON`): when no Python 3 interpreter is
# available, the Perl provenance check still runs and the Python checks are
# skipped without failing configuration.

include(PythonProbe)
find_program(ZHLN_PERL_EXECUTABLE NAMES perl REQUIRED)

if(ZHLN_HAS_PYTHON)
  # ZHLN_GENERATED_INCLUDE_DIR tells the include-provenance check where the
  # configured headers are (include/Zahlen/Version.hpp): they exist in the build
  # tree only, so the source tree alone cannot resolve them. The variable reaches
  # the Perl check through this process's environment.
  execute_process(
    COMMAND
      "${CMAKE_COMMAND}" -E env
      "ZHLN_GENERATED_INCLUDE_DIR=${ZHLN_GENERATED_INCLUDE_DIR}"
      "${Python3_EXECUTABLE}"
      "${CMAKE_SOURCE_DIR}/configure/run_governance_checks.py"
      --perl "${ZHLN_PERL_EXECUTABLE}"
      --cache-file "${CMAKE_BINARY_DIR}/.zhln_governance_cache.json"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    RESULT_VARIABLE _zhln_check_result
    OUTPUT_VARIABLE _zhln_check_output
    ERROR_VARIABLE _zhln_check_error
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_STRIP_TRAILING_WHITESPACE)

  if(NOT _zhln_check_result EQUAL 0)
    message(FATAL_ERROR "${_zhln_check_error}")
  endif()

  if(_zhln_check_output)
    string(REPLACE ";" "\\;" _zhln_check_lines "${_zhln_check_output}")
    string(REPLACE "\n" ";" _zhln_check_lines "${_zhln_check_lines}")
    foreach(_zhln_line IN LISTS _zhln_check_lines)
      if(_zhln_line)
        message(STATUS "${_zhln_line}")
      endif()
    endforeach()
  endif()

  # The deep macro-expansion pass needs the libclang Python bindings and is
  # opt-in: it runs as its own target so a machine without them still configures.
  add_custom_target(
    check_macro_expansions
    COMMAND ${Python3_EXECUTABLE}
            "${CMAKE_SOURCE_DIR}/configure/check_macro_governance.py" --full
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    COMMENT
      "Checking macro expansions with libclang (requires: pip install clang)"
    VERBATIM)
else()
  message(STATUS
    "Python 3 not found (ZHLN_HAS_PYTHON=OFF): skipping Python configure-time governance checks.")
  execute_process(
    COMMAND
      "${ZHLN_PERL_EXECUTABLE}"
      "${CMAKE_SOURCE_DIR}/configure/check_include_provenance.pl"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    RESULT_VARIABLE _zhln_perl_result
    OUTPUT_VARIABLE _zhln_perl_output
    ERROR_VARIABLE _zhln_perl_error
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_STRIP_TRAILING_WHITESPACE)
  if(NOT _zhln_perl_result EQUAL 0)
    message(FATAL_ERROR "${_zhln_perl_error}")
  endif()
  if(_zhln_perl_output)
    message(STATUS "${_zhln_perl_output}")
  endif()
endif()
