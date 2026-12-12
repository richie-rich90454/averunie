#!/usr/bin/env bash
# Builds a Debian package from the Linux portable distribution.
#
# Usage: linux-deb.sh [portable-dir]
# The portable directory is dist/Averunie-<arch>-portable-linux by default.

set -euo pipefail

REPO_ROOT=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
VERSION=$(sed -n 's/^ *VERSION \([0-9][0-9.]*\)$/\1/p' "$REPO_ROOT/CMakeLists.txt" | head -n 1)
[[ -n $VERSION ]] || { echo 'Could not read the project version.' >&2; exit 1; }

PORTABLE=${1:-}
if [[ -z $PORTABLE ]]; then
    PORTABLE=$(find "$REPO_ROOT/dist" -maxdepth 1 -type d -name 'Averunie-*-portable-linux' | head -n 1)
fi
[[ -n $PORTABLE && -d $PORTABLE ]] || { echo 'Linux portable directory not found.' >&2; exit 1; }
[[ -x $PORTABLE/Averunie ]] || { echo "Averunie is missing in $PORTABLE." >&2; exit 1; }

ARCH=$(uname -m)
case "$ARCH" in
    x86_64|amd64) DEB_ARCH=amd64 ;;
    aarch64|arm64) DEB_ARCH=arm64 ;;
    *) DEB_ARCH=$ARCH ;;
esac

STAGE=$(mktemp -d)
trap 'rm -rf -- "$STAGE"' EXIT

install -d "$STAGE/DEBIAN" "$STAGE/usr/bin" "$STAGE/usr/lib/averunie" \
    "$STAGE/usr/share/applications" "$STAGE/usr/share/icons/hicolor/scalable/apps"
cp -a -- "$PORTABLE/." "$STAGE/usr/lib/averunie/"

cat > "$STAGE/usr/bin/averunie" <<'WRAPPER'
#!/bin/sh
export LD_LIBRARY_PATH="/usr/lib/averunie${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
exec /usr/lib/averunie/Averunie "$@"
WRAPPER
chmod 0755 "$STAGE/usr/bin/averunie"

cat > "$STAGE/usr/share/applications/averunie.desktop" <<'DESKTOP'
[Desktop Entry]
Name=Averunie
Comment=Read, inspect, repair, and transform documents offline
Exec=averunie %F
Terminal=false
Type=Application
Categories=Office;Utility;Accessibility;
MimeType=application/pdf;text/markdown;text/csv;
DESKTOP

if [[ -f $REPO_ROOT/resources/icons/averunie.svg ]]; then
    cp -- "$REPO_ROOT/resources/icons/averunie.svg" \
        "$STAGE/usr/share/icons/hicolor/scalable/apps/averunie.svg"
fi

INSTALLED_SIZE=$(du -sk "$STAGE" | cut -f1)
cat > "$STAGE/DEBIAN/control" <<CONTROL
Package: averunie
Version: $VERSION
Section: utils
Priority: optional
Architecture: $DEB_ARCH
Installed-Size: $INSTALLED_SIZE
Maintainer: Averunie contributors <noreply@averunie.org>
Homepage: https://github.com/richie-rich90454/averunie
Description: local-first document accessibility and transformation environment
 Reads, inspects, repairs, OCRs, compresses, redacts, encrypts, and converts
 documents entirely offline, with no account, telemetry, or network access.
CONTROL

OUTPUT_DIR=${OUTPUT_DIR:-$REPO_ROOT/dist}
mkdir -p "$OUTPUT_DIR"
DEB="$OUTPUT_DIR/averunie_${VERSION}_${DEB_ARCH}.deb"
dpkg-deb --root-owner-group --build "$STAGE" "$DEB"
echo "Debian package ready: $DEB"

