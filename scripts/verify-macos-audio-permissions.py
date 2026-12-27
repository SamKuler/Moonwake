#!/usr/bin/env python3
"""Check the macOS player’s signed audio and plug-in capabilities."""

import plistlib
import re
import subprocess
import sys
from pathlib import Path


def verify_process(bundle, expected_entitlements, *, require_runtime=True):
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
        if require_runtime and (not flags or not int(flags[1], 16) & 0x10000):
            sys.exit(f"{bundle} ({arch}) requires Hardened Runtime")
        entitlements = plistlib.loads(signature.stdout) if signature.stdout else {}
        if entitlements != expected_entitlements:
            sys.exit(f"{bundle} ({arch}) expected {expected_entitlements}, found {entitlements}")
    return info


app = Path(sys.argv[1])
store = (app / "Contents/Resources/licenses/THIRD_PARTY_NOTICES.md").exists()
plugin_host = {"com.apple.security.cs.disable-library-validation": True}
if not store:
    plugin_host["com.apple.security.cs.allow-unsigned-executable-memory"] = True
expected = {
    **plugin_host,
    "com.apple.security.device.audio-input": True,
    "com.apple.security.automation.apple-events": True,
}
if store:
    expected.update({
        "com.apple.security.app-sandbox": True,
        "com.apple.security.network.client": True,
        "com.apple.security.device.microphone": True,
        "com.apple.security.files.user-selected.read-write": True,
        "com.apple.security.files.bookmarks.app-scope": True,
    })
    expected["com.apple.security.scripting-targets"] = {
        "com.apple.Music": ["com.apple.Music.playback"],
        "com.spotify.client": ["com.spotify.playback", "com.spotify.library"],
    }
player = verify_process(app, expected)
media_service = app / "Contents/XPCServices/MoonwakeMediaSession.xpc"
if store:
    if media_service.exists():
        sys.exit("Unexpected private media service in the App Store build")
    verify_process(app / "Contents/Helpers/MoonwakePluginScanner.app", {
        "com.apple.security.app-sandbox": True,
        "com.apple.security.inherit": True,
    }, require_runtime=False)
else:
    verify_process(app / "Contents/Helpers/MoonwakePluginScanner.app", plugin_host)
    verify_process(app / "Contents/Helpers/MoonwakeSourceRunner.app", {})
    media = verify_process(media_service, {})
    if (media.get("CFBundleIdentifier") != "com.samkuler.moonwake.media-session"
            or media.get("CFBundlePackageType") != "XPC!"
            or media.get("XPCService", {}).get("ServiceType") != "Application"):
        sys.exit("The media service must be private to Moonwake")
usage_keys = ("NSAppleEventsUsageDescription", "NSMicrophoneUsageDescription",
              "NSAudioCaptureUsageDescription", "NSMotionUsageDescription", "NSLocalNetworkUsageDescription")
for key in usage_keys:
    if not player.get(key):
        sys.exit(f"Moonwake is missing {key}")
for locale in ("en", "zh-Hans", "ja", "ko", "es", "fr"):
    strings = app / "Contents/Resources" / f"{locale}.lproj/InfoPlist.strings"
    entries = plistlib.loads(subprocess.check_output(["/usr/bin/plutil", "-convert", "xml1", "-o", "-", strings]))
    for key in usage_keys:
        if not entries.get(key) or (entries[key] == player[key]) != (locale == "en"):
            sys.exit(f"Missing or incorrect {key} in {strings}")
