#!/usr/bin/env python3
"""Validate the English and Simplified Chinese catalogues without opening Moonwake."""

from collections import Counter
import json
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
LANGUAGES = ROOT / "Resources" / "Languages"
PLACEHOLDER = re.compile(r"\{([A-Za-z_][A-Za-z0-9_]*)\}")
DIRECT_ID = re.compile(r'\bI18n::(?:tr|format)\s*\(\s*"([^"]+)"')


def unique_object(pairs):
    result = {}
    for key, text in pairs:
        if key in result:
            raise ValueError(f"duplicate key {key}")
        if not isinstance(text, str) or not text.strip():
            raise ValueError(f"missing text for {key}")
        result[key] = text
    return result


def load(language):
    result = {}
    for path in sorted(LANGUAGES.glob(f"*.{language}.json")):
        try:
            entries = json.loads(path.read_text(encoding="utf-8"), object_pairs_hook=unique_object)
            if not isinstance(entries, dict) or not entries:
                raise ValueError("expected a non-empty dictionary")
            for key in entries:
                if not key.startswith(path.name.split(".")[0] + "."):
                    raise ValueError(f"wrong namespace for {key}")
                if key in result:
                    raise ValueError(f"duplicate key {key}")
            result.update(entries)
        except ValueError as exc:
            raise ValueError(f"{path.name} — {exc}") from exc
    return result


def check():
    english, chinese = load("en"), load("zh-Hans")
    errors = []
    for key in sorted(english.keys() ^ chinese.keys()):
        errors.append(f"missing translation for {key}")
    for key in sorted(english.keys() & chinese.keys()):
        if Counter(PLACEHOLDER.findall(english[key])) != Counter(PLACEHOLDER.findall(chinese[key])):
            errors.append(f"placeholders differ for {key}")
    for path in sorted((ROOT / "Source").rglob("*")):
        if path.suffix not in (".cpp", ".mm", ".h"):
            continue
        for key in DIRECT_ID.findall(path.read_text(encoding="utf-8")):
            if key not in english:
                errors.append(f"{path.relative_to(ROOT)} uses missing translation {key}")
    if errors:
        raise ValueError("\n".join(errors))
    print(f"Verified {len(english)} English and Simplified Chinese string pairs.")


if __name__ == "__main__":
    try:
        check()
    except ValueError as problem:
        sys.exit(str(problem))
