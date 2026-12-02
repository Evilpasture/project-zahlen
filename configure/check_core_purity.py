#!/usr/bin/env python3
# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later
"""Keep include/Zahlen/Core/ a foundational layer.

Core holds generic mechanisms only. A shared type lives with the subsystem
that owns its meaning (ARCHITECTURE.md section 1.3). This check fails
configuration when a Core header references a domain subsystem or defines a
domain-owned type. Comments and string literals are stripped before scanning;
definitions are matched by declaration shape (struct, class, enum, using,
typedef, #define), not by raw text.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CORE_DIR = ROOT / "include" / "Zahlen" / "Core"
HEADER_SUFFIXES = {".h", ".hh", ".hpp", ".hxx", ".inl", ".ipp", ".cppm", ".ixx"}

# Domain subsystem roots: a Core header includes or imports none of them.
DOMAIN_ROOTS = ("App", "Asset", "Audio", "COM", "Engine", "Physics", "Render")

# Substrings that mark a type as domain-owned. A definition whose name carries
# one of these belongs in the owning subsystem's directory, not in Core.
DOMAIN_MARKERS = (
    "Material",
    "Collision",
    "Physics",
    "Render",
    "Audio",
    "Pacing",
    "PresentTiming",
    "Validation",
    "Swapchain",
    "Vulkan",
    "Jolt",
)

_STRIP = re.compile(
    r"/\*.*?\*/"  # block comment
    r"|//[^\n]*"  # line comment
    r'|"(?:\\.|[^"\\])*"'  # string literal
    r"|'(?:\\.|[^'\\])*'",  # character literal
    re.DOTALL,
)

include_pattern = re.compile(r'^\s*#\s*include\s*[<"]([^<">]+)[>"]', re.MULTILINE)
import_pattern = re.compile(r"^\s*(?:export\s+)?import\s+[<\"]?([:.\w]+)[>\"]?", re.MULTILINE)
struct_pattern = re.compile(r"^\s*(?:struct|class)\s+([A-Za-z_]\w*)", re.MULTILINE)
enum_pattern = re.compile(r"^\s*enum\s+(?:class\s+|struct\s+)?([A-Za-z_]\w*)", re.MULTILINE)
using_pattern = re.compile(r"^\s*using\s+([A-Za-z_]\w*)\s*=", re.MULTILINE)
typedef_pattern = re.compile(r"^\s*typedef\s+[^;]*?([A-Za-z_]\w*)\s*;", re.MULTILINE)
define_pattern = re.compile(r"^\s*#\s*define\s+([A-Za-z_]\w*)", re.MULTILINE)


def strip_comments_and_strings(text: str) -> str:
    def replace(match: re.Match[str]) -> str:
        if match.group(0).startswith(('"', "'")):
            return match.group(0)[0] * 2
        return ""

    return _STRIP.sub(replace, text)

def domain_root_of(path: str) -> str | None:
    """The Zahlen/<root>/ segment an include or import resolves to, if banned."""
    parts = path.replace("\\", "/").split("/")
    if len(parts) >= 2 and parts[0] == "Zahlen" and parts[1] in DOMAIN_ROOTS:
        return parts[1]
    module_parts = path.replace("<", "").replace(">", "").split(".")
    if len(module_parts) >= 2 and module_parts[0] in ("ZHLN", "Zahlen") and module_parts[1] in DOMAIN_ROOTS:
        return module_parts[1]
    return None


def line_of(text: str, position: int) -> int:
    return text.count("\n", 0, position) + 1


def audit_file(path: Path, violations: list[str]) -> None:
    relative = path.relative_to(ROOT).as_posix()
    raw = path.read_text(encoding="utf-8")
    text = strip_comments_and_strings(raw)

    for match in include_pattern.finditer(text):
        target = match.group(1)
        domain = domain_root_of(target)
        if domain is not None:
            violations.append(f"{relative}:{line_of(text, match.start())}: Core includes {target} (owned by Zahlen/{domain}/)")

    for match in import_pattern.finditer(text):
        target = match.group(1)
        domain = domain_root_of(target)
        if domain is not None:
            violations.append(f"{relative}:{line_of(text, match.start())}: Core imports module {target} (owned by Zahlen/{domain}/)")

    definition_matches = [
        *struct_pattern.finditer(text),
        *enum_pattern.finditer(text),
        *using_pattern.finditer(text),
        *typedef_pattern.finditer(text),
        *define_pattern.finditer(text),
    ]
    for match in definition_matches:
        name = match.group(1)
        marker = next((m for m in DOMAIN_MARKERS if m in name), None)
        if marker is not None:
            violations.append(
                f"{relative}:{line_of(text, match.start())}: Core defines domain type '{name}' (marker '{marker}')"
            )


def main() -> int:
    violations: list[str] = []
    scanned = 0
    for path in sorted(CORE_DIR.rglob("*")):
        if not path.is_file() or path.suffix not in HEADER_SUFFIXES:
            continue
        scanned += 1
        audit_file(path, violations)

    if violations:
        print("Core purity violated:", file=sys.stderr)
        for violation in sorted(set(violations)):
            print(f"  - {violation}", file=sys.stderr)
        print(
            "Core holds generic mechanisms only; move the include or the definition to the subsystem that owns it.",
            file=sys.stderr,
        )
        return 1

    print(f"Core purity OK ({scanned} Core headers; no domain includes, imports or definitions).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
