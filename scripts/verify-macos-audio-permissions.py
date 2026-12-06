#!/usr/bin/env python3
"""Check the macOS player’s signed audio and plug-in capabilities."""

import plistlib
import re
import subprocess
import sys
from pathlib import Path


def verify_process(bundle, expected_entitlements):
    info = plistlib.loads((bundle / "Contents/Info.plist").read_bytes())
    executable = bundle / "Contents/MacOS" / info["CFBundleExecutable"]
    architectures = subprocess.check_output(["/usr/bin/lipo", "-archs", executable], text=True).split()
    for arch in architectures:
        signature = subprocess.run(
            ["/usr/bin/codesign", "--display", "--verbose=2", "--architecture", arch,
             "--entitlements", "-", "--xml", bundle],
            capture_output=True, check=True)
        # kSecCodeSignatureRuntime is independent of the entitlements in the signature.
        flags = re.search(rb"\bflags=(0x[0-9a-fA-F]+)", signature.stderr)
        if not flags or not int(flags[1], 16) & 0x10000:
            sys.exit(f"{bundle} ({arch}) requires Hardened Runtime")
        entitlements = plistlib.loads(signature.stdout) if signature.stdout else {}
        if entitlements != expected_entitlements:
            sys.exit(f"{bundle} ({arch}) expected {expected_entitlements}, found {entitlements}")
    return info


app = Path(sys.argv[1])
player = verify_process(app, {
    "com.apple.security.cs.disable-library-validation": True,
    "com.apple.security.device.audio-input": True,
})
for key in ("NSMicrophoneUsageDescription", "NSAudioCaptureUsageDescription", "NSMotionUsageDescription"):
    if not player.get(key):
        sys.exit(f"Moonwake is missing {key}")
