#!/usr/bin/env python3
"""Relink both consumers of FFmpeg with the macOS SDK and the kit's object files."""
import argparse
import json
from pathlib import Path
import subprocess

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--ffmpeg-prefix", type=Path, help="replacement FFmpeg build prefix")
args = parser.parse_args()
root = Path(__file__).resolve().parent
sdk = subprocess.check_output(["xcrun", "--sdk", "macosx", "--show-sdk-path"], text=True).strip()
(root / "output").mkdir(exist_ok=True)
commands = json.loads((root / "commands.json").read_text())
for target in ("core", "host"):
    argv = [item.replace("@SDK@", sdk) for item in commands[target]]
    if args.ffmpeg_prefix:
        prefix = args.ffmpeg_prefix.resolve()
        argv = [str(prefix / item.removeprefix("ffmpeg/")) if item.startswith("ffmpeg/") else item for item in argv]
    subprocess.run(["xcrun", "clang++", *argv], cwd=root, check=True)
