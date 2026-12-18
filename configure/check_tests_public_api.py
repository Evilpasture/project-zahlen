#!/usr/bin/env python3
# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later
"""Reject tests that include engine internals.

The tests/ tree may only exercise public behaviour through public headers:

  * include/Zahlen/** (Core APIs)
  * app/include/App/** (application and host APIs)
  * plugins/**, extensions/**, and gameplay/** (optional public layers)
  * the in-tree test framework
  * third-party and standard-library headers

Including anything under src/ — engine systems, render internals, cooker
headers, and the rest of the private implementation — is forbidden. Do not
add ${PROJECT_SOURCE_DIR}/src to a test include path to work around this.

There is no allowlist and no exemption. A suite that needs an error to return
declares its own enum and returns `std::expected<T, ThatEnum>` (see
ZHLN::Test::TestFailure in TestsFramework.hpp): the framework carries the
failure, and the type it came from stays the suite's own business.
"""

from __future__ import annotations

import json
import os
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TESTS = ROOT / "tests"
SRC = ROOT / "src"
INCLUDE = ROOT / "include"
OPTIONAL_PUBLIC_ROOTS = (
    ROOT / "app" / "include",
    ROOT / "plugins",
    ROOT / "extensions",
    ROOT / "extensions" / "net",
    ROOT / "gameplay",
)
EXTERN = ROOT / "extern"
THIRD_PARTY = ROOT / "third_party"

SOURCE_SUFFIXES = {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".cppm", ".ixx"}
CMAKE_NAMES = {"CMakeLists.txt"}

# Bare-name lookup only needs trees tests can actually include. Walking
# extern/ (Slang, Jolt, …) on every `#include "Foo.hpp"` is what made this
# check dominate CMake configure after those vendors landed.
BARE_HEADER_ROOTS = (TESTS, INCLUDE, *OPTIONAL_PUBLIC_ROOTS, SRC)
SKIP_DIR_NAMES = {".git", "build", ".cache", "__pycache__"}

include_pattern = re.compile(r'^\s*#\s*include\s*([<"])([^>"]+)[>"]', re.MULTILINE)
src_include_dir_pattern = re.compile(
    r"\$\{(?:PROJECT|CMAKE)_SOURCE_DIR\}/src\b"
    r"|\$\{PROJECT_SOURCE_DIR\}[/\\]src\b"
    r"|\$\{CMAKE_SOURCE_DIR\}[/\\]src\b"
)

# Path prefixes that only exist as engine internals. Public counterparts live
# under Zahlen/ (Zahlen/render, Zahlen/physics, Zahlen/ecs, Zahlen/Threading).
INTERNAL_PREFIXES = (
    "src/",
    "Core/",
    "Engine/",
    "Render/",
    "Vulkan/",
    "Presentation/",
    "Window/",
    "Physics/",
    "ECS/",
    "Audio/",
    "Threading/",
    "engine/",
    "render/",
    "vulkan/",
    "presentation/",
    "window/",
    "filesystem/",
    "physics/",
    "ecs/",
    "gltf/",
    "audio/",
    "utils/zcook/",
    "threading/",
)

PUBLIC_PREFIXES = (
    "Zahlen/",
    "ALife/",
    "Animation/",
    "VFX/",
)


def normalize(include: str) -> str:
    return include.replace("\\", "/").lstrip("./")


def looks_internal_prefix(include: str) -> bool:
    if include.startswith(PUBLIC_PREFIXES):
        return False
    return include.startswith(INTERNAL_PREFIXES) or any(
        f"/{prefix}" in f"/{include}" for prefix in INTERNAL_PREFIXES
    )


def exists_under(root: Path, include: str) -> bool:
    if not root.is_dir():
        return False
    candidate = root / include
    return candidate.is_file()


def file_name_index() -> dict[str, list[Path]]:
    """Map basename → paths, built once per process."""
    index: dict[str, list[Path]] = {}
    for root in BARE_HEADER_ROOTS:
        if not root.is_dir():
            continue
        for dirpath, dirnames, filenames in os.walk(root, followlinks=False):
            dirnames[:] = [name for name in dirnames if name not in SKIP_DIR_NAMES]
            for name in filenames:
                index.setdefault(name, []).append(Path(dirpath) / name)
    return index


_BARE_INDEX: dict[str, list[Path]] | None = None


def resolve_bare_header(include: str) -> list[Path]:
    """Locate a slash-free include name inside public/test/src trees."""
    global _BARE_INDEX
    if _BARE_INDEX is None:
        _BARE_INDEX = file_name_index()
    return _BARE_INDEX.get(Path(include).name, [])


def include_is_internal(include: str, source: Path) -> bool:
    include = normalize(include)
    if not include:
        return False
    if include == "TestsFramework.hpp" or include.endswith("/TestsFramework.hpp"):
        return False
    # A public-looking namespace does not make a build-tree internal header
    # public. Check this before accepting the broad Zahlen/ prefix.
    if include.startswith("Zahlen/Engine/Internal/"):
        return True
    if include.startswith(PUBLIC_PREFIXES):
        return False
    if looks_internal_prefix(include):
        return True

    relative = (source.parent / include).resolve()
    try:
        relative.relative_to(SRC.resolve())
        return True
    except ValueError:
        pass

    if exists_under(INCLUDE, include) or any(exists_under(root, include) for root in OPTIONAL_PUBLIC_ROOTS) or exists_under(TESTS, include):
        return False
    if exists_under(EXTERN, include) or exists_under(THIRD_PARTY, include):
        return False
    if exists_under(SRC, include):
        return True

    if "/" not in include:
        hits = resolve_bare_header(include)
        src_hits = [path for path in hits if SRC.resolve() in path.resolve().parents]
        public_hits = [path for path in hits if path not in src_hits]
        if src_hits and not public_hits:
            return True

    return False


def collect_source_violations() -> list[str]:
    violations: list[str] = []
    for path in TESTS.rglob("*"):
        if path.suffix.lower() not in SOURCE_SUFFIXES or not path.is_file():
            continue
        text = path.read_text(encoding="utf-8", errors="ignore")
        for match in include_pattern.finditer(text):
            include = match.group(2)
            if include_is_internal(include, path):
                rel = path.relative_to(ROOT)
                violations.append(f"{rel} includes engine internal '{include}'")
    return violations


def collect_cmake_violations() -> list[str]:
    violations: list[str] = []
    for path in TESTS.rglob("*"):
        if path.name not in CMAKE_NAMES and path.suffix.lower() != ".cmake":
            continue
        if not path.is_file():
            continue
        text = path.read_text(encoding="utf-8", errors="ignore")
        if src_include_dir_pattern.search(text):
            violations.append(f"{path.relative_to(ROOT)} adds src/ to a test include path")
    return violations


def main() -> int:
    violations = collect_source_violations() + collect_cmake_violations()
    if violations:
        print("tests/ must only exercise public behaviour:", file=sys.stderr)
        for violation in violations:
            print(f"  - {violation}", file=sys.stderr)
        print(
            "Remove the internal include or rewrite the test against a public header "
            "(include/Zahlen, app/include/App, plugins/, extensions/, or gameplay/). "
            "Do not add src/ to test include directories.",
            file=sys.stderr,
        )
        return 1
    print("tests/ public-API boundary OK.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
