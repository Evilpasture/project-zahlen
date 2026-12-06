#!/usr/bin/env python3
# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later
"""Keep precompiled headers from force-including the shared private layer.

A precompiled header is not an ordinary header: every translation unit of the
target gets its contents before its own first line, whether or not the unit
asked for any of it. So a private header in a PCH is the one way a private type
can appear in a file whose `#include` list never mentions it -- the file
compiles, the code reads as if the type were ambient, and no grep finds the
dependency.

That is what happened to the error model while it was being moved out of the
SDK: `target_precompile_headers(zahlen_engine ... src/core/Error.hpp)` and
`#include <core/Error.hpp>` in `src/render/RenderPCH.hpp` handed `ErrorCode` to
every engine and render TU. Only some of those files use it; all of them looked
like they did. The model is private, so a TU that uses it has to say so, and a
build system that says it for them is the leak.

The rule, scoped to where the harm is:

  * A PCH may be a subsystem's own aggregate header -- `src/render/RenderPCH.hpp`
    pulls in `vulkan/Rendering.hpp`, and that is a real precompilation win for a
    target whose units all include it anyway.
  * A PCH may not name a header under the shared bottom layer: `src/core/` and
    `src/engine/com/`. Those are used by a minority of units, so precompiling
    them turns an optional dependency into a universal one.

The walk is one level deep on purpose. A PCH file's own include list is the
build system speaking, and that is the thing that cannot be grepped from a
translation unit. What those headers include in turn is ordinary source: a unit
that includes `render/Render.hpp` can read it. (That the vulkan headers pull
`core/ErrorCode.hpp` in transitively is a real, separate dependency -- it makes
the model ambient in the whole render build -- but it is fixed by changing those
headers, not by changing the PCH, and this check says so rather than pretending.)

`check_public_header_purity.py` enforces the same rule from the other side, for
anything an SDK consumer can include. This is the build-side half.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

# Include roots, most public first. A first-party include is resolved against
# these in order; the first hit decides what it is.
PUBLIC_ROOTS = (ROOT / "include", ROOT / "toolkit", ROOT / "app" / "include")
PRIVATE_ROOT = ROOT / "src"

# The shared bottom layer: never a PCH dependency, directly or transitively.
SHARED_PRIVATE_ROOTS = (ROOT / "src" / "core", ROOT / "src" / "engine" / "com")

SOURCE_SUFFIXES = {".h", ".hh", ".hpp", ".hxx", ".inl", ".ipp"}

include_pattern = re.compile(r"^\s*#\s*include\s*[<\"]([^>\"]+)[>\"]", re.MULTILINE)
pch_call = re.compile(r"target_precompile_headers\s*\(", re.S)
genex_language = re.compile(r"^\$<\$<COMPILE_LANGUAGE:[^>]*>:(.*)>$")
quoted = re.compile(r'"([^"]+)"')

# ${CMAKE_CURRENT_SOURCE_DIR} is the declaring file's own directory; the other two
# are the top of the source tree.
SOURCE_ROOT_MARKERS = (
    ("${CMAKE_CURRENT_SOURCE_DIR}/", False),
    ("${PROJECT_SOURCE_DIR}/", True),
    ("${CMAKE_SOURCE_DIR}/", True),
)


def first_party(include: str) -> Path | None:
    """Resolve a first-party include, or None for a system/third-party one."""
    for root in PUBLIC_ROOTS + (PRIVATE_ROOT,):
        candidate = root / include
        if candidate.is_file():
            return candidate
    return None


def in_shared_private_layer(path: Path) -> bool:
    for root in SHARED_PRIVATE_ROOTS:
        try:
            path.relative_to(root)
            return True
        except ValueError:
            continue
    return False


def iter_cmake_files():
    yield ROOT / "CMakeLists.txt"
    for pattern in ("*/CMakeLists.txt", "*/*/CMakeLists.txt", "cmake/*.cmake"):
        yield from sorted(ROOT.glob(pattern))


def balanced_call(text: str, start: int) -> str:
    """Return the argument text of the call whose '(' is at `start`."""
    depth = 0
    for index in range(start, len(text)):
        char = text[index]
        if char == "(":
            depth += 1
        elif char == ")":
            depth -= 1
            if depth == 0:
                return text[start + 1: index]
    return text[start + 1:]


def pch_entries(cmake_file: Path) -> list[str]:
    try:
        text = cmake_file.read_text(errors="ignore")
    except OSError:
        return []
    entries: list[str] = []
    for match in pch_call.finditer(text):
        for token in quoted.findall(balanced_call(text, match.end() - 1)):
            token = token.strip()
            if token.endswith(("CMakeLists.txt", ".cmake")) or token.startswith("#"):
                continue
            entries.append(token)
    return entries


def source_path(token: str, cmake_dir: Path) -> Path | None:
    """Turn a PCH argument into a path, or None when it is not a first-party file."""
    genex = genex_language.match(token)
    if genex:
        token = genex.group(1)
    if token.startswith("<"):
        return None
    for marker, from_root in SOURCE_ROOT_MARKERS:
        if token.startswith(marker):
            base = ROOT if from_root else cmake_dir
            candidate = base / token[len(marker):]
            return candidate if candidate.is_file() else None
    if token.startswith("$"):
        return None
    # A bare relative entry is relative to the CMake file that declares it.
    for base in (cmake_dir, ROOT, PRIVATE_ROOT):
        candidate = base / token.lstrip("./")
        if candidate.is_file():
            return candidate
    return None


def reachable(path: Path, depth: int, seen: set[Path]) -> list[list[Path]]:
    """Paths from `path` to any shared-private header it includes directly."""
    if path in seen or depth < 0:
        return []
    seen.add(path)
    try:
        text = path.read_text(errors="ignore")
    except OSError:
        return []

    trails: list[list[Path]] = []
    for include in include_pattern.findall(text):
        resolved = first_party(include)
        if resolved is None:
            continue
        if in_shared_private_layer(resolved):
            trails.append([path, resolved])
            continue
        for trail in reachable(resolved, depth - 1, seen):
            trails.append([path] + trail)
    return trails


def rel(path: Path) -> str:
    return path.relative_to(ROOT).as_posix()


def main() -> int:
    violations: list[str] = []
    checked = 0

    for cmake_file in iter_cmake_files():
        if not cmake_file.is_file():
            continue
        cmake_rel = rel(cmake_file)
        for token in pch_entries(cmake_file):
            header = source_path(token, cmake_file.parent)
            if header is None:
                continue
            checked += 1
            if in_shared_private_layer(header):
                violations.append(
                    f"{cmake_rel}: precompiled header '{rel(header)}' is in the shared private layer"
                )
                continue
            for trail in reachable(header, depth=0, seen=set()):
                chain = " -> ".join(rel(step) for step in trail)
                violations.append(f"{cmake_rel}: precompiled header '{rel(header)}' force-includes {chain}")

    if violations:
        print("Precompiled headers must not inject the shared private layer:")
        for violation in sorted(set(violations)):
            print(f"  - {violation}")
        print(
            "A PCH reaches every translation unit of its target, so a src/core or src/engine/com header in\n"
            "one compiles as if every unit had included it: the units that do use the type never say so,\n"
            "and the ones that do not still carry it. Name the header in the files that need it."
        )
        return 1

    print(f"Precompiled headers OK ({checked} entr{'y' if checked == 1 else 'ies'} checked).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
