#!/usr/bin/env python3
# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later
"""Keep file paths out of the engine's audio surface.

libzahlen_engine reads assets through the host that installs the asset bytes, so
nothing inside it may name a file. Audio was the last leak: an
AudioSourceComponent held a String128 filepath, an AudioEvent held a String64, and
src/audio/AudioContext.cpp handed both to ma_sound_init_from_file(), which opens
the path with the CRT -- after every other asset path had supposedly been closed.

Two rules keep it closed:

  1. No translation unit in src/ initialises a miniaudio object from a path. The
     "from file" constructors are the only way a decoded clip can reach the OS
     filesystem; a clip arrives as encoded bytes from the host
     (AudioContext::CacheClip), is decoded once with ma_decode_memory, and plays
     from an ma_audio_buffer over that PCM.
  2. No field of the audio surface stores a path. A component or an event names a
     clip by AssetID; the loader resolves the path in its own vocabulary.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

SOURCE_SUFFIXES = frozenset({".cpp", ".cc", ".cxx", ".hpp", ".hh", ".h", ".inl", ".ipp"})

# Rule 1: file-backed miniaudio constructors.
FORBIDDEN_CALLS = (
    "ma_sound_init_from_file",
    "ma_sound_init_from_file_w",
    "ma_decoder_init_file",
    "ma_decoder_init_file_w",
    "ma_resource_manager_register_file",
)

# Rule 2: the audio surface -- the component and the event a caller fills in.
# Scoped to audio on purpose: a diagnostic's `file` field is a source location and
# ModelPrefab::virtualPath describes cook-time input, so neither is this rule.
FIELD_SCOPES = (
    "include/Zahlen/Audio",
    "src/audio",
)

PATH_FIELD_RE = re.compile(
    r"^\s*(?:ZHLN::)?(?:String(?:32|64|128|256)|std::string|std::filesystem::path|const char\s*\*)\s+"
    r"(\w*(?:[Pp]ath|[Ff]ile)\w*)\s*(?:\{[^}]*\})?\s*;",
    re.MULTILINE,
)


def sources(base: Path):
    if not base.is_dir():
        return []
    return sorted(p for p in base.rglob("*") if p.is_file() and p.suffix in SOURCE_SUFFIXES)


def strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def main() -> int:
    errors: list[str] = []

    for source in sources(ROOT / "src"):
        text = strip_comments(source.read_text(encoding="utf-8", errors="ignore"))
        for token in FORBIDDEN_CALLS:
            if token in text:
                errors.append(
                    f"{source.relative_to(ROOT).as_posix()}: calls {token}() "
                    "(a clip reaches the engine as cached bytes, never as a path)"
                )

    for scope in FIELD_SCOPES:
        for header in sources(ROOT / scope):
            rel = header.relative_to(ROOT).as_posix()
            text = strip_comments(header.read_text(encoding="utf-8", errors="ignore"))
            for match in PATH_FIELD_RE.finditer(text):
                errors.append(
                    f"{rel}: field '{match.group(1)}' stores a path "
                    "(name the clip by AssetID; the loader owns the path)"
                )

    if errors:
        print("Audio filesystem boundary violations:", file=sys.stderr)
        for error in errors:
            print(f"  {error}", file=sys.stderr)
        return 1

    print("Audio filesystem boundary OK (no path-backed audio in the engine).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
