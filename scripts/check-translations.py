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
DIRECT_ID = re.compile(r'\bI18n::(tr|format)\s*\(\s*"([^"]+)"')
FORMAT_LIST = re.compile(r"\bI18n::format\s*\(\s*([^,;\n]+?)\s*,\s*(?=\{)")
TOKEN = re.compile(r'"(?:\\.|[^"\\])*"|[{}]')
ARGUMENT = re.compile(r'\{\s*"([A-Za-z_][A-Za-z0-9_]*)"\s*,')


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
    native_sources = set()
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
                if re.search(r"[{}]", PLACEHOLDER.sub("", entries[key])):
                    raise ValueError(f"malformed placeholder in {key}")
                if language == "en" and key.startswith("native."):
                    if entries[key] in native_sources:
                        raise ValueError(f"ambiguous JUCE source text for {key}")
                    native_sources.add(entries[key])
            result.update(entries)
        except ValueError as exc:
            raise ValueError(f"{path.name} — {exc}") from exc
    if not result:
        raise ValueError(f"no strings for {language}")
    return result


def check_calls(source, english):
    for operation, key in DIRECT_ID.findall(source):
        if key not in english:
            yield f"uses missing translation {key}"
        elif operation == "tr" and PLACEHOLDER.search(english[key]):
            yield f"{key} needs format arguments"

    # Check literal initializer lists, including calls with a singular/plural
    # choice. Skip expressions whose keys or arguments are computed at runtime.
    for call in FORMAT_LIST.finditer(source):
        keys = re.findall(r'"([\w.]+)"', call[1])
        if not keys:
            continue
        depth = 0
        for token in TOKEN.finditer(source, call.end()):
            if token[0] == "{":
                depth += 1
            elif token[0] == "}":
                depth -= 1
            if depth == 0:
                break
        names = ARGUMENT.findall(source[call.end():token.end()])
        if not names:
            continue
        for key in keys:
            if key not in english:
                yield f"uses missing format {key}"
                continue
            expected = set(PLACEHOLDER.findall(english[key]))
            if sorted(names) != sorted(expected):
                yield f"{key} expects {sorted(expected)}, received {sorted(names)}"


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
        for problem in check_calls(path.read_text(encoding="utf-8"), english):
            errors.append(f"{path.relative_to(ROOT)} {problem}")
    if errors:
        raise ValueError("\n".join(errors))
    print(f"Verified {len(english)} English and Simplified Chinese string pairs.")


if __name__ == "__main__":
    try:
        check()
    except ValueError as problem:
        sys.exit(str(problem))
