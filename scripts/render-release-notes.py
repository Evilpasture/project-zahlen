#!/usr/bin/env python3
# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later

"""Render packaging/release-notes.md from build metadata without bash/YAML quoting."""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

PLACEHOLDER_RE = re.compile(r"\{\{([A-Z0-9_]+)\}\}")


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Render release notes from a Markdown template and packaged toolchain metadata."
    )
    parser.add_argument(
        "--template",
        type=Path,
        default=Path("packaging/release-notes.md"),
        help="Path to the Markdown release-notes template (default: packaging/release-notes.md)",
    )
    parser.add_argument(
        "--toolchain-json",
        type=Path,
        required=True,
        help="Path to toolchain.json containing id, compiler, and compiler_version",
    )
    parser.add_argument(
        "--fingerprint-file",
        type=Path,
        required=True,
        help="Path to KEY-FINGERPRINT.txt",
    )
    parser.add_argument(
        "--backends-file",
        type=Path,
        default=None,
        help="Optional path to window-backends.txt (defaults to 'wayland=ON x11=OFF' if absent)",
    )
    parser.add_argument(
        "--glibc-baseline",
        required=True,
        help="Minimum glibc version enforced for the release (e.g. 2.35)",
    )
    parser.add_argument(
        "--release-tag",
        required=True,
        help="Git release tag (e.g. v0.8.0)",
    )
    parser.add_argument(
        "--output",
        type=Path,
        required=True,
        help="Output path for rendered Markdown (or '-' for stdout)",
    )
    return parser.parse_args()


def read_required_field(data: dict[str, object], key: str, source: Path) -> str:
    value = data.get(key)
    if not isinstance(value, str) or not value.strip():
        raise SystemExit(f"error: {source} is missing a non-empty string field '{key}'")
    return value.strip()


def main() -> int:
    args = parse_args()

    template = args.template.read_text(encoding="utf-8")
    toolchain = json.loads(args.toolchain_json.read_text(encoding="utf-8"))
    if not isinstance(toolchain, dict):
        raise SystemExit(f"error: {args.toolchain_json} must contain a JSON object")

    fingerprint = args.fingerprint_file.read_text(encoding="utf-8").strip()
    if not fingerprint:
        raise SystemExit(f"error: {args.fingerprint_file} is empty")

    backends = "wayland=ON x11=OFF"
    if args.backends_file is not None and args.backends_file.is_file():
        text = args.backends_file.read_text(encoding="utf-8").strip()
        if text:
            backends = text

    values = {
        "TOOLCHAIN_ID": read_required_field(toolchain, "id", args.toolchain_json),
        "COMPILER": read_required_field(toolchain, "compiler", args.toolchain_json),
        "COMPILER_VERSION": read_required_field(toolchain, "compiler_version", args.toolchain_json),
        "GLIBC_BASELINE": args.glibc_baseline.strip(),
        "KEY_FINGERPRINT": fingerprint,
        "WINDOW_BACKENDS": backends,
        "RELEASE_TAG": args.release_tag.strip(),
    }

    for key, val in values.items():
        if not val:
            raise SystemExit(f"error: empty value for template placeholder '{key}'")

    unknown: list[str] = []

    def replace(match: re.Match[str]) -> str:
        name = match.group(1)
        if name not in values:
            unknown.append(name)
            return match.group(0)
        return values[name]

    rendered = PLACEHOLDER_RE.sub(replace, template)
    if unknown:
        names = ", ".join(sorted(set(unknown)))
        raise SystemExit(f"error: {args.template} contains unknown placeholder(s): {names}")
    if "{{" in rendered or "}}" in rendered:
        raise SystemExit(f"error: {args.template} left malformed placeholder delimiters in output")

    if str(args.output) == "-":
        sys.stdout.write(rendered)
    else:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(rendered, encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
