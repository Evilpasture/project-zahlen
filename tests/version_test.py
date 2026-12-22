#!/usr/bin/env python3
# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check release version metadata.

Usage:
    tests/version_test.py                 # report and check
    tests/version_test.py --check         # exit 1 on any disagreement
    tests/version_test.py --check --tag v0.4.0
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CMAKE = ROOT / "CMakeLists.txt"
PACKAGING_README = ROOT / "packaging" / "README.md"
ZAHLEN_CLI_REMOTE = ROOT / "utils" / "zahlen" / "src" / "remote.cpp"
ZAHLEN_CLI_CMAKE = ROOT / "utils" / "zahlen" / "CMakeLists.txt"

CALVER_RE = re.compile(r"^\d{4}\.\d{2}\.\d{2}$")


def project_version() -> str:
    for line in CMAKE.read_text(encoding="utf-8").splitlines():
        match = re.match(
            r"^[ \t]*project\(zahlen[ \t]+VERSION[ \t]+(\d+\.\d+\.\d+)", line
        )
        if match:
            return match.group(1)
    raise SystemExit(f"{CMAKE}: no 'project(zahlen VERSION x.y.z' line")


def zahlen_cli_project_version() -> str:
    matches = re.findall(
        r"^[ \t]*project\(zahlen VERSION ([0-9]+\.[0-9]+\.[0-9]+) LANGUAGES CXX\)[ \t]*$",
        ZAHLEN_CLI_CMAKE.read_text(encoding="utf-8"),
        re.MULTILINE,
    )
    if len(matches) != 1:
        raise SystemExit(
            f"{ZAHLEN_CLI_CMAKE}: expected exactly one "
            "'project(zahlen VERSION x.y.z LANGUAGES CXX)' line"
        )
    return matches[0]


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--check", action="store_true", help="exit 1 on any disagreement"
    )
    parser.add_argument(
        "--tag", default="", help="release tag that must match the version"
    )
    args = parser.parse_args()

    expected = project_version()
    problems: list[str] = []
    notes: list[str] = [f"CMakeLists.txt PROJECT_VERSION   {expected}"]

    # --- zahlen CLI CalVer --------------------------------------------------------
    calver = zahlen_cli_project_version()
    notes.append(f"utils/zahlen/CMakeLists.txt CalVer   {calver}")
    if not CALVER_RE.match(calver):
        problems.append(
            f"utils/zahlen/CMakeLists.txt version is {calver!r}, "
            "expected CalVer YYYY.MM.DD"
        )

    # --- the tag, when asked ------------------------------------------------
    if args.tag:
        notes.append(f"release tag                     {args.tag}")
        if args.tag != f"v{expected}":
            problems.append(f"release tag {args.tag} does not match v{expected}")

    for note in notes:
        print(note)
    for problem in problems:
        print(f"error: {problem}", file=sys.stderr)
    if problems and args.check:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
