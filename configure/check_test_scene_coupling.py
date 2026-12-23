#!/usr/bin/env python3
# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later

"""Three absolute rules for tests/, no ledger and no recorded counts.

1. `tests/render/` never writes engine settings directly. A render suite states
   the scene it captures through tests/helpers/TestScene.hpp
   (`PatchCaptureSettings` / `PatchCamera` for a partial change, an
   `ApplyCaptureSettings` / `PlaceCamera` value for a whole one), so a renamed
   settings field edits one translation unit instead of every suite that paints
   a picture. Reading a live value goes through `CaptureSettingsOf` /
   `CameraSetupOf` for the same reason: reaching into `gfx.post` would put the
   engine's field names back in the suites.

2. `tests/render/` never names the light component or its classification. A
   suite describes a light as a `LightSetup` value (`AddLight` / `PlaceLight` /
   `PatchLight`, `LightOf` to read one back, `LightEntities` to count them), so
   a reshaped light component or a renamed `LightType` enumerator edits one
   translation unit.

3. `tests/` has no `int main(`. Every suite is a `test_*` free function or a
   struct discovered by the generated ztest epilogue TU, so a new file cannot
   arrive as a private executable with its own home-grown assertions.

Both are counts of zero. Nothing here records "as many as today": a rule that
fails only when a number grows turns every deletion, every collapsed assertion
and every added test case into a second edit, so a stale cap teaches the next
author to edit the cap instead of the code.
"""

from __future__ import annotations

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
TESTS = ROOT / "tests"

RENDER_SETTINGS_WRITE = re.compile(r"\b(?:ApplySettings|PatchSettings)\s*\(")
RENDER_SETTINGS_FIELD = re.compile(
    r"(?:\.(?:post|environment|shadows|rayTracing|antiAliasing)\s*\.|\bRender\s*::\s*(?:Post|AA|Shadows|RT|Env|Presets|SettingGroup)\s*(?:::|<))"
)
RENDER_LIGHT_SURFACE = re.compile(r"\bComponents\s*::\s*LightComponent\b|\bLightType\s*::")
RAW_MAIN = re.compile(r"^[ \t]*int[ \t]+main[ \t]*\(", re.MULTILINE)
SOURCES = (".cpp", ".cxx", ".cc", ".hpp", ".hxx", ".ipp", ".inl")


def strip_comments_and_strings(text: str) -> str:
    """Replace comments and string/char literals with spaces, keeping offsets."""
    out = []
    i = 0
    n = len(text)
    while i < n:
        c = text[i]
        if c == "/" and i + 1 < n and text[i + 1] == "/":
            j = text.find("\n", i)
            j = n if j < 0 else j
            out.append(" " * (j - i))
            i = j
        elif c == "/" and i + 1 < n and text[i + 1] == "*":
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append(" " * (j - i))
            i = j
        elif c in "\"'":
            quote = c
            j = i + 1
            while j < n:
                if text[j] == "\\":
                    j += 2
                    continue
                if text[j] == quote:
                    j += 1
                    break
                if text[j] == "\n":
                    break
                j += 1
            out.append(" " * (j - i))
            i = j
        else:
            out.append(c)
            i += 1
    return "".join(out)


def iter_sources(directory: pathlib.Path):
    if not directory.is_dir():
        return
    for path in sorted(directory.rglob("*")):
        if path.suffix in SOURCES and path.is_file():
            yield path


def main() -> int:
    problems: list[str] = []
    render_files = 0
    test_files = 0

    for path in iter_sources(TESTS / "render"):
        render_files += 1
        code = strip_comments_and_strings(path.read_text(encoding="utf-8", errors="replace"))
        for match in RENDER_SETTINGS_WRITE.finditer(code):
            line = code.count("\n", 0, match.start()) + 1
            problems.append(
                f"{path.relative_to(ROOT)}:{line}: writes engine settings directly; "
                "express it as a CaptureSettings delta via helpers/TestScene.hpp"
            )
        for match in RENDER_SETTINGS_FIELD.finditer(code):
            line = code.count("\n", 0, match.start()) + 1
            problems.append(
                f"{path.relative_to(ROOT)}:{line}: reads an engine settings field directly; "
                "take the value from CaptureSettingsOf via helpers/TestScene.hpp"
            )
        for match in RENDER_LIGHT_SURFACE.finditer(code):
            line = code.count("\n", 0, match.start()) + 1
            problems.append(
                f"{path.relative_to(ROOT)}:{line}: names the light component directly; "
                "describe the light as a LightSetup via helpers/TestScene.hpp"
            )

    for path in iter_sources(TESTS):
        test_files += 1
        code = strip_comments_and_strings(path.read_text(encoding="utf-8", errors="replace"))
        for match in RAW_MAIN.finditer(code):
            line = code.count("\n", 0, match.start()) + 1
            problems.append(
                f"{path.relative_to(ROOT)}:{line}: defines main(); tests are test_* functions "
                "or suites discovered by ztest"
            )

    if problems:
        print("Test scene coupling violations:", file=sys.stderr)
        for problem in problems:
            print("  " + problem, file=sys.stderr)
        return 1

    print(f"Test scene coupling OK ({render_files} render files, {test_files} test files).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
