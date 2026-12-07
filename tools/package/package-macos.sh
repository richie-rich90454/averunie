#!/usr/bin/env bash
# Assemble the macOS portable distribution, mirroring package-windows.ps1.
#
# Output:
#   dist/Averunie-<arch>-portable-macos/          portable directory
#   dist/Averunie-<arch>-portable-macos.zip       created only after the smoke check passes
#
# Qt is deployed with macdeployqt, which copies the frameworks and plugins into
# Averunie.app and writes the bundle's qt.conf. The worker and CLI executables
# are copied next to the bundle. Debug builds are refused. This script must run
# on macOS.

set -euo pipefail

SCRIPT_DIR=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
REPO_ROOT=$(cd -- "$SCRIPT_DIR/../.." && pwd)

BUILD_DIR=''
OUTPUT_DIR=''
QT_ROOT=''

usage() {
    cat <<'EOF'
Usage: package-macos.sh [options]

Options:
  --build-dir <dir>   Build directory (default: build/macos-release)
  --output-dir <dir>  Output directory (default: dist)
  --qt-root <dir>     Qt installation prefix that contains bin/ and lib/
  -h, --help          Show this help

The Qt prefix is taken from --qt-root, then QT_ROOT or QT_ROOT_DIR, then
qtpaths6/qmake6, then .deps/Qt/*/macos.
EOF
}

die() {
    printf 'error: %s\n' "$*" >&2
    exit 1
}

info() {
    printf '%s\n' "$*"
}

while (($#)); do
    case "$1" in
        --build-dir) BUILD_DIR=${2:?--build-dir requires a value}; shift 2 ;;
        --output-dir) OUTPUT_DIR=${2:?--output-dir requires a value}; shift 2 ;;
        --qt-root) QT_ROOT=${2:?--qt-root requires a value}; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) die "unknown argument: $1 (use --help)" ;;
    esac
done

[[ $(uname -s) == Darwin ]] || die 'this script packages a macOS distribution and must run on macOS.'

case $(uname -m) in
    arm64) ARCH=arm64 ;;
    x86_64) ARCH=x64 ;;
    *) ARCH=$(uname -m) ;;
esac
DIST_NAME="Averunie-${ARCH}-portable-macos"

# ---------------------------------------------------------------- build type --

BUILD_DIR=${BUILD_DIR:-$REPO_ROOT/build/macos-release}
[[ -d $BUILD_DIR ]] || die "build directory '$BUILD_DIR' does not exist. Build the macos-release preset first."
BUILD_DIR=$(cd -- "$BUILD_DIR" && pwd)
CACHE=$BUILD_DIR/CMakeCache.txt
[[ -f $CACHE ]] || die "CMakeCache.txt was not found in '$BUILD_DIR'. Configure and build the macos-release preset first."

build_type=$(sed -n 's/^CMAKE_BUILD_TYPE:[^=]*=//p' "$CACHE" | head -n 1)
version=$(sed -n 's/^CMAKE_PROJECT_VERSION:[^=]*=//p' "$CACHE" | head -n 1)
version=${version:-0.1.0}

[[ -n $build_type ]] || die "could not determine CMAKE_BUILD_TYPE from '$CACHE'. Refusing to package an unknown configuration."
case $build_type in
    [Dd]ebug) die "refusing to package a Debug build (CMAKE_BUILD_TYPE=$build_type). Build the macos-release preset instead." ;;
    Release|RelWithDebInfo|MinSizeRel) ;;
    *) die "refusing to package unsupported build type '$build_type'." ;;
esac

# --------------------------------------------------------------- artifacts ---

APP_BUNDLE=$(find "$BUILD_DIR" -type d -name 'Averunie.app' -not -path '*/Debug/*' -print 2>/dev/null | head -n 1)
[[ -n $APP_BUNDLE ]] || die "Averunie.app was not found under '$BUILD_DIR'. Build the macos-release preset first."
APP_BIN=$APP_BUNDLE/Contents/MacOS/Averunie
[[ -x $APP_BIN ]] || die "the executable '$APP_BIN' is missing from the application bundle."

find_artifact() {
    local name=$1
    find "$BUILD_DIR" -type f -name "$name" -not -path '*/Debug/*' -print 2>/dev/null | head -n 1
}

ARTIFACTS=()
for optional in AverunieWorker averunie-cli; do
    found=$(find_artifact "$optional")
    if [[ -n $found ]]; then
        ARTIFACTS+=("$found")
    else
        info "warning: $optional was not found in '$BUILD_DIR'; it will not be included." >&2
    fi
done

# ------------------------------------------------------------------- Qt ------

find_qt_root() {
    if [[ -n $QT_ROOT ]]; then printf '%s\n' "$QT_ROOT"; return; fi
    if [[ -n ${QT_ROOT_DIR:-} ]]; then printf '%s\n' "$QT_ROOT_DIR"; return; fi
    local candidate
    candidate=$(qtpaths6 --query QT_INSTALL_PREFIX 2>/dev/null || true)
    if [[ -n $candidate ]]; then printf '%s\n' "$candidate"; return; fi
    candidate=$(qmake6 -query QT_INSTALL_PREFIX 2>/dev/null || true)
    if [[ -n $candidate ]]; then printf '%s\n' "$candidate"; return; fi
    if [[ -d $REPO_ROOT/.deps/Qt ]]; then
        candidate=$(find "$REPO_ROOT/.deps/Qt" -type d -path '*/macos' 2>/dev/null | sort | tail -n 1)
        if [[ -n $candidate ]]; then printf '%s\n' "$candidate"; return; fi
    fi
}

QT_ROOT=$(find_qt_root)
[[ -n $QT_ROOT ]] || die 'Qt was not found. Pass --qt-root <prefix>, set QT_ROOT, or install Qt under .deps/Qt/<version>/macos.'

MACDEPLOYQT=$QT_ROOT/bin/macdeployqt
[[ -x $MACDEPLOYQT ]] || MACDEPLOYQT=$(command -v macdeployqt 2>/dev/null || true)
[[ -n $MACDEPLOYQT && -x $MACDEPLOYQT ]] || die "macdeployqt was not found under '$QT_ROOT/bin' or on PATH. Pass --qt-root."

# ----------------------------------------------------------------- staging ---

OUTPUT_DIR=${OUTPUT_DIR:-$REPO_ROOT/dist}
mkdir -p "$OUTPUT_DIR"
OUTPUT_DIR=$(cd -- "$OUTPUT_DIR" && pwd)
DEST=$OUTPUT_DIR/$DIST_NAME
ZIP=$OUTPUT_DIR/$DIST_NAME.zip

if [[ -e $DEST ]]; then
    info "Removing previous staging directory '$DEST'..."
    rm -rf -- "$DEST"
fi
mkdir -p "$DEST"

ditto "$APP_BUNDLE" "$DEST/Averunie.app"
info 'Copied Averunie.app'

for artifact in "${ARTIFACTS[@]}"; do
    install -m 0755 "$artifact" "$DEST/"
    info "Copied $(basename "$artifact")"
done

info "Deploying Qt frameworks with '$MACDEPLOYQT'..."
"$MACDEPLOYQT" "$DEST/Averunie.app" -always-overwrite -no-translations

# ------------------------------------------------------- themes and fonts ---

copy_tree() {
    local src=$1 dst=$2
    [[ -d $src ]] || return 0
    mkdir -p "$dst"
    cp -a -- "$src/." "$dst/"
}

copy_tree "$REPO_ROOT/resources/themes" "$DEST/themes"
copy_tree "$REPO_ROOT/resources/fonts" "$DEST/fonts/NotoSans"
copy_tree "$REPO_ROOT/models" "$DEST/models"

# -------------------------------------------------------------- licenses ----

mkdir -p "$DEST/licenses/application"
if [[ -f $REPO_ROOT/LICENSE ]]; then
    cp -- "$REPO_ROOT/LICENSE" "$DEST/licenses/application/LICENSE-GPL-3.0-or-later.txt"
fi
copy_tree "$REPO_ROOT/licenses" "$DEST/licenses"

# ----------------------------------------------- portable runtime layout ----

for directory in data cache logs; do
    mkdir -p "$DEST/$directory"
done
: > "$DEST/portable.flag"

cat > "$DEST/README.txt" <<EOF
Averunie $version - macOS $ARCH portable distribution
=====================================================

Open Averunie.app. No installer or administrator rights are required.
Application data is kept in the data, cache and logs directories next to the
bundle (portable.flag enables portable mode).

Gatekeeper
----------
This build is not signed or notarized unless the release says so. On first
launch, right-click Averunie.app and choose Open, or remove the quarantine
attribute:
  xattr -dr com.apple.quarantine Averunie.app

Command line
------------
./averunie-cli --help
./averunie-cli --version

Optional external tools
-----------------------
Ghostscript and LibreOffice are not bundled. Install them separately only if
you want their features; Averunie runs without them.

Licenses
--------
See the licenses directory for the application license (GPL-3.0-or-later),
third-party notices and the generated software bill of materials.
EOF

# ------------------------------------------------------------ smoke check ---

run_with_timeout() {
    local seconds=$1
    shift
    "$@" &
    local pid=$!
    (
        sleep "$seconds"
        kill -TERM "$pid" 2>/dev/null || true
    ) &
    local watcher=$!
    wait "$pid"
    local status=$?
    kill "$watcher" 2>/dev/null || true
    wait "$watcher" 2>/dev/null || true
    return $status
}

info 'Smoke check: Averunie --version'
set +e
QT_QPA_PLATFORM=offscreen run_with_timeout 15 "$APP_BIN" --version
status=$?
set -e
if ((status != 0)); then
    die "Averunie --version exited with code $status. The package was not created."
fi

# ----------------------------------------------------------------- archive --

rm -f -- "$ZIP"
info "Creating '$ZIP'..."
ditto -c -k --sequesterRsrc --keepParent "$DEST" "$ZIP"

info "Portable distribution ready: $ZIP"
