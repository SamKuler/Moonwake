#!/usr/bin/env bash
# Moonwake virtual audio developer artifacts; requires Xcode and macOS 12+ SDK support.
set -euo pipefail

if [[ ${1:-} == --help || ${1:-} == -h ]]; then
    echo "Usage: $0 [output-directory]"
    echo "Builds an ad-hoc signed MoonwakeVirtual.driver and an unsigned developer pkg."
    exit 0
fi
if [[ $# -gt 1 || $(uname -s) != Darwin ]]; then
    echo "Usage: $0 [output-directory] (macOS with Xcode required)" >&2
    exit 1
fi

repo_root=$(cd "$(dirname "$0")/.." && pwd)
output=${1:-"$repo_root/build-virtual-audio-macos"}
mkdir -p "$output"
output=$(cd "$output" && pwd)
revision=79cd37dda712e215a28301529955210213df6bd7
archive_sha256=d05ef0484ae2229ad838d258453a4aec4589293bd44bba6333882941412e4c9e
version=0.6.0
bundle_id=com.samkuler.moonwake.virtual-audio
archive="$output/BlackHole-$revision.tar.gz"
work=$(mktemp -d "$output/work.XXXXXX")
trap 'rm -rf "$work"' EXIT

if [[ ! -f "$archive" ]]; then
    curl --fail --location --retry 3 \
        "https://codeload.github.com/ExistentialAudio/BlackHole/tar.gz/$revision" \
        --output "$work/source.tar.gz"
    mv "$work/source.tar.gz" "$archive"
fi
printf '%s  %s\n' "$archive_sha256" "$archive" | shasum -a 256 --check

tar -xzf "$archive" -C "$work"
source_root="$work/BlackHole-$revision"
xcodebuild -project "$source_root/BlackHole.xcodeproj" -scheme BlackHole \
    -configuration Release -derivedDataPath "$work/DerivedData" \
    "CONFIGURATION_BUILD_DIR=$work/Products" \
    PRODUCT_NAME=MoonwakeVirtual "PRODUCT_BUNDLE_IDENTIFIER=$bundle_id" \
    "MARKETING_VERSION=$version" 'ARCHS=arm64 x86_64' ONLY_ACTIVE_ARCH=NO \
    MACOSX_DEPLOYMENT_TARGET=12.0 CODE_SIGNING_ALLOWED=NO \
    'GCC_PREPROCESSOR_DEFINITIONS=$(inherited) kNumber_Of_Channels=2 kDriver_Name=\"Moonwake\" kPlugIn_BundleID=\"com.samkuler.moonwake.virtual-audio\" kPlugIn_Icon=\"MoonwakeVirtual.icns\"' \
    > "$output/xcodebuild.log" 2>&1 || { cat "$output/xcodebuild.log" >&2; exit 1; }

driver="$work/Products/MoonwakeVirtual.driver"
resources="$driver/Contents/Resources"
# Replace upstream artwork in the product; upstream source remains unchanged.
rm "$resources/BlackHole.icns"
mkdir -p "$work/MoonwakeVirtual.iconset"
cat > "$work/icon.swift" <<'SWIFT'
import AppKit
let bitmap = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: 1024, pixelsHigh: 1024,
    bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false,
    colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0)!
NSGraphicsContext.saveGraphicsState()
NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: bitmap)
NSColor(calibratedRed: 0.08, green: 0.11, blue: 0.16, alpha: 1).setFill()
NSBezierPath(roundedRect: NSRect(x: 0, y: 0, width: 1024, height: 1024),
    xRadius: 210, yRadius: 210).fill()
NSColor(calibratedRed: 0.84, green: 0.87, blue: 0.75, alpha: 1).setFill()
NSBezierPath(ovalIn: NSRect(x: 180, y: 180, width: 664, height: 664)).fill()
NSColor(calibratedRed: 0.08, green: 0.11, blue: 0.16, alpha: 1).setFill()
NSBezierPath(ovalIn: NSRect(x: 370, y: 310, width: 570, height: 570)).fill()
NSGraphicsContext.restoreGraphicsState()
try bitmap.representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: CommandLine.arguments[1]))
SWIFT
xcrun swift -module-cache-path "$work/SwiftModuleCache" "$work/icon.swift" "$work/icon.png"
for size in 16 32 128 256 512; do
    sips -z "$size" "$size" "$work/icon.png" \
        --out "$work/MoonwakeVirtual.iconset/icon_${size}x${size}.png" >/dev/null
    double=$((size * 2))
    sips -z "$double" "$double" "$work/icon.png" \
        --out "$work/MoonwakeVirtual.iconset/icon_${size}x${size}@2x.png" >/dev/null
done
iconutil -c icns "$work/MoonwakeVirtual.iconset" -o "$resources/MoonwakeVirtual.icns"

# A distinct factory ID allows coexistence with the upstream BlackHole driver.
plist="$driver/Contents/Info.plist"
factory=7F7709E8-8014-4F37-9FB3-F9BEB892DB62
/usr/libexec/PlistBuddy -c 'Delete :CFPlugInFactories' "$plist"
/usr/libexec/PlistBuddy -c 'Add :CFPlugInFactories dict' "$plist"
/usr/libexec/PlistBuddy -c "Add :CFPlugInFactories:$factory string BlackHole_Create" "$plist"
/usr/libexec/PlistBuddy -c "Set :CFPlugInTypes:443ABAB8-E7B3-491A-B985-BEB9187030DB:0 $factory" "$plist"
cp "$source_root/LICENSE" "$resources/LICENSE-BlackHole.txt"
cat > "$resources/MoonwakeVirtual-NOTICE.txt" <<NOTICE
Moonwake Virtual Audio, by Sam Kuler
Derived from BlackHole $version ($revision), Copyright (C) 2019 Existential Audio Inc.
GPL-3.0; see LICENSE-BlackHole.txt. No warranty.
Moonwake build customization: device/bundle name, 2 channels, crescent icon, factory UUID,
and ad-hoc developer signature (2026-10-30). Upstream C source is unchanged.
Source archive SHA256: $archive_sha256
Rebuild with scripts/build-virtual-audio-macos.sh from the accompanying Moonwake source.
NOTICE
codesign --force --sign - "$driver"
codesign --verify --deep --strict --verbose=2 "$driver"
for architecture in arm64 x86_64; do
    lipo "$driver/Contents/MacOS/MoonwakeVirtual" -verify_arch "$architecture"
done

stage="$work/package-root"
mkdir -p "$stage/Library/Audio/Plug-Ins/HAL"
ditto --norsrc --noextattr "$driver" "$stage/Library/Audio/Plug-Ins/HAL/MoonwakeVirtual.driver"
pkgbuild --root "$stage" \
    --identifier "$bundle_id" --version "$version" --ownership recommended \
    --install-location / "$work/MoonwakeVirtual-$version-developer.pkg"

# Keep the matching source, license and reproduction instructions with the artifacts.
ditto "$driver" "$output/MoonwakeVirtual.driver"
cp "$work/MoonwakeVirtual-$version-developer.pkg" "$output/"
cp "$source_root/LICENSE" "$output/LICENSE-BlackHole.txt"
mkdir -p "$work/rebuild/scripts" "$work/rebuild/docs"
cp "$repo_root/scripts/build-virtual-audio-macos.sh" "$work/rebuild/scripts/"
cp "$repo_root/docs/system-audio-macos.md" "$work/rebuild/docs/"
ditto "$work/rebuild" "$output/rebuild"
(
    cd "$output"
    shasum -a 256 "BlackHole-$revision.tar.gz" "MoonwakeVirtual-$version-developer.pkg" \
        LICENSE-BlackHole.txt rebuild/scripts/build-virtual-audio-macos.sh \
        rebuild/docs/system-audio-macos.md > SHA256SUMS
)
echo "Driver: $output/MoonwakeVirtual.driver"
echo "Unsigned developer package: $output/MoonwakeVirtual-$version-developer.pkg"
echo "Source and build instructions: $output"
echo "Build only. Installation, CoreAudio restart and audio device selection are separate actions."
