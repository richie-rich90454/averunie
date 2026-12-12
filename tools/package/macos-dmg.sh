#!/usr/bin/env bash
# Builds a macOS disk image from the macOS portable distribution.
#
# Usage: macos-dmg.sh [portable-dir]

set -euo pipefail

REPO_ROOT=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
VERSION=$(sed -n 's/^ *VERSION \([0-9][0-9.]*\)$/\1/p' "$REPO_ROOT/CMakeLists.txt" | head -n 1)
[[ -n $VERSION ]] || { echo 'Could not read the project version.' >&2; exit 1; }

PORTABLE=${1:-}
if [[ -z $PORTABLE ]]; then
    PORTABLE=$(find "$REPO_ROOT/dist" -maxdepth 1 -type d -name 'Averunie-*-portable-macos*' | head -n 1)
fi
[[ -n $PORTABLE && -d $PORTABLE ]] || { echo 'macOS portable directory not found.' >&2; exit 1; }

OUTPUT_DIR=${OUTPUT_DIR:-$REPO_ROOT/dist}
mkdir -p "$OUTPUT_DIR"
DMG="$OUTPUT_DIR/Averunie-$VERSION-macos.dmg"
rm -f -- "$DMG"
hdiutil create -volname Averunie -srcfolder "$PORTABLE" -ov -format UDZO "$DMG"
echo "macOS disk image ready: $DMG"

