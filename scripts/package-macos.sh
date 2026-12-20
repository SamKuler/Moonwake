#!/bin/bash
set -euo pipefail

repo_root="$(cd "$(dirname "$0")/.." && pwd)"
build_dir="${1:-$repo_root/build-release}"
app_bundle="$build_dir/Moonwake_artefacts/Release/Moonwake.app"
if grep -q '^MOONWAKE_SIGNED_CHECKS:BOOL=ON$' "$build_dir/CMakeCache.txt" 2>/dev/null; then
    echo "Rebuild with MOONWAKE_SIGNED_CHECKS=OFF before packaging." >&2
    exit 1
fi

if [[ ! -d "$app_bundle" ]]; then
    echo "Release app not found: $app_bundle" >&2
    echo "Build the Moonwake Release target before packaging." >&2
    exit 1
fi

codesign --verify --deep --strict --verbose=2 "$app_bundle"
version="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$app_bundle/Contents/Info.plist")"
output_dir="$build_dir/packages"
mkdir -p "$output_dir"
staging_dir="$(mktemp -d "$output_dir/.moonwake-package.XXXXXX")"
trap 'rm -rf "$staging_dir"' EXIT
mkdir "$staging_dir/payload"
staged_app="$staging_dir/payload/Moonwake.app"
ditto "$app_bundle" "$staged_app"
python3 "$repo_root/scripts/verify-macos-audio-permissions.py" "$staged_app"
load_commands="$(otool -L "$staged_app/Contents/MacOS/Moonwake")"
if [[ "$load_commands" == *"@rpath/libooa.0.dylib ("* ]]; then
    if [[ $# -ne 4 ]]; then
        echo "Usage: $0 MOONWAKE_BUILD OOA_BUILD FFMPEG_SOURCE_ARCHIVE EIGEN_SOURCE_ARCHIVE" >&2
        exit 1
    fi
    codesign --verify --strict --verbose=2 "$staged_app/Contents/Frameworks/libooa.0.dylib"
    python3 "$repo_root/scripts/object-audio-package.py" --host-build "$build_dir" \
        --app "$staged_app" --core-build "$2" --ffmpeg-archive "$3" --eigen-archive "$4"
fi
codesign --verify --deep --strict --verbose=2 "$staged_app"
ln -s /Applications "$staging_dir/payload/Applications"

filename="Moonwake-$version-macOS.dmg"
hdiutil create -volname Moonwake -srcfolder "$staging_dir/payload" \
    -format UDZO "$staging_dir/$filename"
hdiutil verify "$staging_dir/$filename"
mv "$staging_dir/$filename" "$output_dir/$filename"
(cd "$output_dir" && shasum -a 256 "$filename" > "$filename.sha256")
echo "Created $output_dir/$filename"
