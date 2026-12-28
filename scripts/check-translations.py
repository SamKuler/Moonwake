#!/usr/bin/env python3
"""Validate every shipped interface catalogue without opening Moonwake."""

from collections import Counter
import json
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
LANGUAGES = ROOT / "Resources" / "Languages"
# The release contract is checked independently of the embedded C++ registry.
SUPPORTED = ("en", "zh-Hans", "ja", "ko", "es", "fr")
PLACEHOLDER = re.compile(r"\{([A-Za-z_][A-Za-z0-9_]*)\}")
DIRECT_ID = re.compile(r'\bI18n::(tr|format)\s*\(\s*"([^"]+)"\s*(?=[,)])')
FORMAT_LIST = re.compile(
    r'\bI18n::format\s*\(\s*'
    r'(?:[^,;?]+\?\s*"([\w.]+)"\s*:\s*)?'
    r'"([\w.]+)"\s*,\s*(?=\{)')
TOKEN = re.compile(r'''//[^\n]*|/\*[\s\S]*?\*/|"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*'|\S''')
ARGUMENT = re.compile(r'\{\s*"([^"]*)"\s*,')


def unique_object(pairs):
    result = {}
    for key, text in pairs:
        if key in result:
            raise ValueError(f"duplicate key {key}")
        if not isinstance(text, str) or not text.strip():
            raise ValueError(f"missing text for {key}")
        if re.search(r"[\x00-\x08\x0b-\x1f\ufffd]", text):
            raise ValueError(f"invalid character in {key}")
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
                # JUCE retries wcsftime on a zero result. Avoid invalid directives
                # and characters that can't be encoded in the macOS C locale.
                if key == "library.dateFormat":
                    tokens = sorted(re.findall(r"%([Ybmd])", entries[key]))
                    if (not re.fullmatch(r"(?:%[Ybmd]|[., /-])+", entries[key])
                            or tokens not in (["Y", "b", "d"], ["Y", "d", "m"])):
                        raise ValueError(f"unsafe date format in {key}")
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


def literal_arguments(source, start):
    """Return direct argument names, [] for {} and None for a computed list."""
    names = []
    depth = 0
    for token in TOKEN.finditer(source, start):
        text = token[0]
        if text.startswith(("//", "/*")):
            continue
        if text == "{":
            if depth == 1:
                name = ARGUMENT.match(source, token.start())
                if not name:
                    return None
                names.append(name[1])
            depth += 1
        elif text == "}":
            depth -= 1
            if depth == 0:
                return names
        elif depth == 1 and text != ",":
            return None
    return None


def check_calls(source, english):
    for operation, key in DIRECT_ID.findall(source):
        if key not in english:
            yield f"uses missing translation {key}"
        elif operation == "tr" and PLACEHOLDER.search(english[key]):
            yield f"{key} needs format arguments"

    # Check literal initializer lists, including calls with a singular/plural
    # choice. Skip expressions whose keys or arguments are computed at runtime.
    for call in FORMAT_LIST.finditer(source):
        names = literal_arguments(source, call.end())
        if names is None:
            continue
        for key in filter(None, call.groups()):
            if key not in english:
                if call[1] is not None:  # DIRECT_ID already checked single literal keys.
                    yield f"uses missing format {key}"
                continue
            expected = set(PLACEHOLDER.findall(english[key]))
            if sorted(names) != sorted(expected):
                yield f"{key} expects {sorted(expected)}, received {sorted(names)}"


def check_captions(english):
    # Only literal text layers in the built-in skins use JUCE translations.
    # Technical meter legends retain the same units across languages.
    legends = {"VU", "0 VU", "dBFS", "RMS · dBFS", "M", "S", "I", "M LUFS", "S LUFS",
               "I LUFS", "MOM", "SHORT", "INT"}
    known = {value for key, value in english.items() if key.startswith("native.")} | legends
    for path in sorted((ROOT / "Resources" / "Skins").glob("*/components/*.json")):
        pending = [json.loads(path.read_text(encoding="utf-8"))]
        while pending:
            item = pending.pop()
            if isinstance(item, list):
                pending.extend(item)
            elif isinstance(item, dict):
                pending.extend(item.values())
                text = item.get("text")
                if item.get("type") == "text" and isinstance(text, str) and text not in known:
                    if any(c.isalpha() for c in text):
                        yield f"{path.relative_to(ROOT)} has unmapped built-in caption {text!r}"


def check():
    english = load("en")
    errors = list(check_captions(english))
    modules = {key.partition(".")[0] for key in english}
    expected = {f"{module}.{language}.json" for module in modules for language in SUPPORTED}
    actual = {path.name for path in LANGUAGES.glob("*.json")}
    for name in sorted(expected - actual):
        errors.append(f"missing catalogue {name}")
    for name in sorted(actual - expected):
        errors.append(f"unexpected catalogue {name}")
    for language in SUPPORTED:
        if language == "en":
            continue
        local = load(language)
        for key in sorted(english.keys() - local.keys()):
            errors.append(f"{language}: missing translation for {key}")
        for key in sorted(local.keys() - english.keys()):
            errors.append(f"{language}: unexpected translation for {key}")
        for key in sorted(english.keys() & local.keys()):
            if Counter(PLACEHOLDER.findall(english[key])) != Counter(PLACEHOLDER.findall(local[key])):
                errors.append(f"{language}: placeholders differ for {key}")
            # Tabs delimit shortcut columns. Line breaks separate help headings,
            # body paragraphs, and status details used by the UI.
            if re.findall(r"[\n\t]", english[key]) != re.findall(r"[\n\t]", local[key]):
                errors.append(f"{language}: layout separators differ for {key}")
    for path in sorted((ROOT / "Source").rglob("*")):
        if path.suffix not in (".cpp", ".mm", ".h"):
            continue
        for problem in check_calls(path.read_text(encoding="utf-8"), english):
            errors.append(f"{path.relative_to(ROOT)} {problem}")
    if errors:
        raise ValueError("\n".join(errors))
    print(f"Verified {len(english)} keys in {len(SUPPORTED)} languages "
          f"({len(expected)} catalogues, {len(english) * len(SUPPORTED)} entries).")


if __name__ == "__main__":
    try:
        check()
    except ValueError as problem:
        sys.exit(str(problem))
