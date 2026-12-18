#!/usr/bin/env python3
# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later
"""Keep the shipped surface from reaching into src/.

include/ and app/include/ are what gets installed: everything under them is
shipped to an SDK consumer. src/ is what is compiled into libzahlen_engine and
the private libraries around it, and is never installed. The app layer's sources
are held to the same rule for the same reason -- a host that needs a src/ header
to build proves the SDK is not enough, and an out-of-tree host cannot have one. A public header that includes a
private one therefore cannot be built out of tree -- the header is not there --
so the breakage lands on a user, at the first #include, with an error that
names a path they have never seen.

The error model moved under src/ (core/ErrorCode.hpp and friends, with the COM
registry in src/engine/com/); this check is what stops it -- or any other
private header -- from being pulled back into the SDK one convenience #include
at a time. src/ is a build-only include root, so such an include would compile
in-tree, which is exactly why the rule has to be textual.

Public headers may include:
  * other include/ headers, spelled <Zahlen/...>
  * app/include/ headers, spelled <App/...> (host surface, same install set)
  * standard library and third-party headers
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
INCLUDE = ROOT / "include"
APP_INCLUDE = ROOT / "app" / "include"
APP = ROOT / "app"
SRC = ROOT / "src"

# Headers for the installed sets, plus implementation files: the app layer's
# sources are held to the same rule, and a .cpp that reaches into src/ is the
# same leak with a smaller blast radius.
SOURCE_SUFFIXES = {".h", ".hh", ".hpp", ".hxx", ".inl", ".ipp", ".cpp", ".cc", ".cxx"}
SKIP_DIR_NAMES = {".git", "build", "__pycache__"}

include_pattern = re.compile(r"^\s*#\s*include\s*([<\"])([^>\"]+)[>\"]", re.MULTILINE)

# Directory names that only exist under src/. Deliberately narrow: a public
# header may legitimately be called Numbers.hpp, and "<utils/...>" inside
# include/ would be a false positive, so only the roots that really live in
# src/ are listed.
PRIVATE_ROOTS = (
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
    "core/",
    "engine/",
    "render/",
    "vulkan/",
    "presentation/",
    "window/",
    "filesystem/",
    "physics/",
    "ecs/",
    "audio/",
    "threading/",
    "utils/zcook/",
)


def resolve_target(include: str) -> Path | None:
    """Return the file an include names, if it lives under src/."""
    normalized = include.replace("\\", "/")
    if normalized.startswith("src/"):
        candidate = ROOT / normalized
        return candidate if candidate.is_file() else None
    candidate = SRC / normalized
    return candidate if candidate.is_file() else None


def violations_in(path: Path, shipped: str) -> list[str]:
    text = path.read_text(encoding="utf-8", errors="ignore")
    rel = path.relative_to(ROOT).as_posix()
    found: list[str] = []
    for match in include_pattern.finditer(text):
        include = match.group(2)
        normalized = include.replace("\\", "/")
        if normalized.startswith("src/") or normalized.startswith(PRIVATE_ROOTS):
            target = resolve_target(include)
            where = target.relative_to(ROOT).as_posix() if target is not None else "src/"
            found.append(f"{rel}: includes private header '{include}' ({where}); {shipped}")
    return found


# What each root is, for the message a violation prints. `include/` and
# `app/include/` are installed SDK sets; `app/`'s sources are the host layer,
# written against that SDK the way any out-of-tree host is.
SCAN_ROOTS: tuple[tuple[Path, str], ...] = (
    (INCLUDE, "include/ is installed and src/ is not"),
    (APP_INCLUDE, "app/include/ is installed and src/ is not"),
    (APP, "the app layer builds against the SDK; a consumer has no src/ to include"),
    (ROOT / "plugins", "plugins are out-of-tree shared libraries: src/ is not shipped and not linkable"),
    (ROOT / "extensions", "extensions ship as their own libraries: src/ is not shipped and not linkable"),
    (ROOT / "utils", "tools build against the installed SDK, not against the engine's private tree"),
    (ROOT / "samples", "samples are SDK consumers by definition"),
)


# One subtree is exempt, and it is a build-time generator rather than a consumer:
# utils/zshader parses the engine's own shader declarations with the engine's own
# reflection headers to emit the specialization constants the renderer then
# compiles. It is not shipped, it is not an SDK consumer, and pretending
# otherwise would mean duplicating the layout it reflects. Everything else under
# utils/ is held to the rule.
EXEMPT_SUBTREES: tuple[Path, ...] = (ROOT / "utils" / "zshader",)


def exempt(path: Path) -> bool:
    return any(root in path.parents for root in EXEMPT_SUBTREES)


def scan() -> tuple[list[str], int]:
    violations: list[str] = []
    count = 0
    seen: set[Path] = set()
    for root, shipped in SCAN_ROOTS:
        if not root.is_dir():
            continue
        for path in sorted(root.rglob("*")):
            if path in seen or not path.is_file() or path.suffix.lower() not in SOURCE_SUFFIXES:
                continue
            if any(part in SKIP_DIR_NAMES for part in path.parts) or exempt(path):
                continue
            seen.add(path)
            count += 1
            violations.extend(violations_in(path, shipped))
    return violations, count


def main() -> int:
    violations, count = scan()

    if violations:
        print("The shipped surface must be self-contained; src/ is never installed.", file=sys.stderr)
        for violation in violations:
            print(f"  - {violation}", file=sys.stderr)
        print(
            "\nMove the header out of include/ (src/core/, src/engine/com/) and keep the\n"
            "public face a forward declaration or a plain data type. A public header that\n"
            "needs an internal one means the internal one is still part of the API.",
            file=sys.stderr,
        )
        return 1

    print(f"public header purity OK ({count} shipped headers/sources; none reach into src/).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
