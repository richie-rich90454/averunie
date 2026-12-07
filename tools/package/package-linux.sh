#!/usr/bin/env bash
# Assemble the Linux portable distribution, mirroring package-windows.ps1.
#
# Output:
#   dist/Averunie-<arch>-portable-linux/          portable directory
#   dist/Averunie-<arch>-portable-linux.tar.gz    created only after the smoke check passes
#
# linuxdeployqt is deprecated, so Qt is deployed by copying the Qt shared
# libraries next to the executables, copying the Qt plugins and writing a
# qt.conf. System libraries (glibc, X11, fontconfig, ...) are not bundled and
# remain prerequisites of the target distribution.
#
# Debug builds are refused. This script must run on Linux.

set -euo pipefail

SCRIPT_DIR=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
REPO_ROOT=$(cd -- "$SCRIPT_DIR/../.." && pwd)

BUILD_DIR=''
OUTPUT_DIR=''
QT_ROOT=''

usage() {
    cat <<'EOF'
Usage: package-linux.sh [options]

Options:
  --build-dir <dir>   Build directory (default: build/linux-release)
  --output-dir <dir>  Output directory (default: dist)
  --qt-root <dir>     Qt installation prefix that contains lib/ and plugins/
  -h, --help          Show this help

The Qt prefix is taken from --qt-root, then QT_ROOT or QT_ROOT_DIR, then
qtpaths6/qmake6, then .deps/Qt/*/gcc_64.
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

[[ $(uname -s) == Linux ]] || die 'this script packages a Linux distribution and must run on Linux.'

case $(uname -m) in
    x86_64|amd64) ARCH=x64 ;;
    aarch64|arm64) ARCH=arm64 ;;
    *) ARCH=$(uname -m) ;;
esac
DIST_NAME="Averunie-${ARCH}-portable-linux"

# ---------------------------------------------------------------- build type --

BUILD_DIR=${BUILD_DIR:-$REPO_ROOT/build/linux-release}
[[ -d $BUILD_DIR ]] || die "build directory '$BUILD_DIR' does not exist. Build the linux-release preset first."
BUILD_DIR=$(cd -- "$BUILD_DIR" && pwd)
CACHE=$BUILD_DIR/CMakeCache.txt
[[ -f $CACHE ]] || die "CMakeCache.txt was not found in '$BUILD_DIR'. Configure and build the linux-release preset first."

build_type=$(sed -n 's/^CMAKE_BUILD_TYPE:[^=]*=//p' "$CACHE" | head -n 1)
version=$(sed -n 's/^CMAKE_PROJECT_VERSION:[^=]*=//p' "$CACHE" | head -n 1)
version=${version:-0.1.0}

[[ -n $build_type ]] || die "could not determine CMAKE_BUILD_TYPE from '$CACHE'. Refusing to package an unknown configuration."
case $build_type in
    [Dd]ebug) die "refusing to package a Debug build (CMAKE_BUILD_TYPE=$build_type). Build the linux-release preset instead." ;;
    Release|RelWithDebInfo|MinSizeRel) ;;
    *) die "refusing to package unsupported build type '$build_type'." ;;
esac

# --------------------------------------------------------------- artifacts ---

find_artifact() {
    local name=$1
    find "$BUILD_DIR" -type f -name "$name" -not -path '*/Debug/*' -print 2>/dev/null | head -n 1
}

APP=$(find_artifact Averunie)
[[ -n $APP ]] || die "Averunie was not found under '$BUILD_DIR'. Build the linux-release preset first."

ARTIFACTS=("$APP")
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
        candidate=$(find "$REPO_ROOT/.deps/Qt" -type d -path '*/gcc_64' 2>/dev/null | sort | tail -n 1)
        if [[ -n $candidate ]]; then printf '%s\n' "$candidate"; return; fi
    fi
}

QT_ROOT=$(find_qt_root)
[[ -n $QT_ROOT ]] || die 'Qt was not found. Pass --qt-root <prefix>, set QT_ROOT, or install Qt under .deps/Qt/<version>/gcc_64.'
QT_LIB=$QT_ROOT/lib
QT_PLUGINS=$QT_ROOT/plugins
[[ -d $QT_LIB ]] || die "Qt library directory '$QT_LIB' does not exist."
[[ -d $QT_PLUGINS ]] || die "Qt plugin directory '$QT_PLUGINS' does not exist."

command -v ldd >/dev/null 2>&1 || die 'ldd is required to resolve the Qt libraries used by the executables.'

# ----------------------------------------------------------------- staging ---

OUTPUT_DIR=${OUTPUT_DIR:-$REPO_ROOT/dist}
mkdir -p "$OUTPUT_DIR"
OUTPUT_DIR=$(cd -- "$OUTPUT_DIR" && pwd)
DEST=$OUTPUT_DIR/$DIST_NAME
TARBALL=$OUTPUT_DIR/$DIST_NAME.tar.gz

if [[ -e $DEST ]]; then
    info "Removing previous staging directory '$DEST'..."
    rm -rf -- "$DEST"
fi
mkdir -p "$DEST"

for artifact in "${ARTIFACTS[@]}"; do
    install -m 0755 "$artifact" "$DEST/"
    info "Copied $(basename "$artifact")"
done

# Copy the Qt shared libraries the executables actually need. cp -L stores the
# real file under its soname so the dynamic loader finds it without symlinks.
ldd_output=$(for artifact in "${ARTIFACTS[@]}"; do ldd "$artifact" 2>/dev/null; done)

missing=$(printf '%s\n' "$ldd_output" | awk '/=> not found/ {print $1}' | grep -E '^libQt6' || true)
[[ -z $missing ]] || die "unresolved Qt libraries: $missing. Check the Qt installation or --qt-root."

mapfile -t qt_deps < <(printf '%s\n' "$ldd_output" \
    | awk '/=> \// {print $3}' \
    | grep -E '/lib(Qt6|icu)[^/]*\.so' \
    | sort -u)
((${#qt_deps[@]})) || die "could not resolve any Qt libraries with ldd. Check --qt-root and the executable."
for lib in "${qt_deps[@]}"; do
    [[ -f $lib ]] || die "resolved Qt library '$lib' does not exist."
    cp -L -- "$lib" "$DEST/"
done
info "Deployed ${#qt_deps[@]} Qt shared libraries."

for plugin_dir in platforms imageformats iconengines tls pdf; do
    if [[ -d $QT_PLUGINS/$plugin_dir ]]; then
        mkdir -p "$DEST/$plugin_dir"
        cp -a -- "$QT_PLUGINS/$plugin_dir/." "$DEST/$plugin_dir/"
    fi
done

cat > "$DEST/qt.conf" <<'EOF'
[Paths]
Prefix = .
Plugins = .
EOF

cat > "$DEST/Averunie.sh" <<'EOF'
#!/usr/bin/env bash
# Launcher: the Qt libraries are stored next to this script.
HERE=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
export LD_LIBRARY_PATH="$HERE${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
exec "$HERE/Averunie" "$@"
EOF
chmod 0755 "$DEST/Averunie.sh"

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
Averunie $version - Linux $ARCH portable distribution
=====================================================

Run ./Averunie.sh (it adds the bundled Qt libraries to LD_LIBRARY_PATH).
The Qt plugins are configured through qt.conf in this directory. Application
data is kept in the data, cache and logs directories next to the launcher
(portable.flag enables portable mode).

Prerequisites
-------------
A desktop Linux system with glibc, X11 or Wayland, fontconfig and the usual
graphics libraries. The Qt runtime is bundled here; the rest of the system
libraries are not.

Command line
------------
LD_LIBRARY_PATH=. ./averunie-cli --help
LD_LIBRARY_PATH=. ./averunie-cli --version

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

info 'Smoke check: Averunie --version'
set +e
QT_QPA_PLATFORM=offscreen LD_LIBRARY_PATH="$DEST" timeout 15 "$DEST/Averunie" --version
status=$?
set -e
if ((status != 0)); then
    die "Averunie --version exited with code $status. The package was not created."
fi

# ----------------------------------------------------------------- archive --

rm -f -- "$TARBALL"
info "Creating '$TARBALL'..."
tar -czf "$TARBALL" -C "$OUTPUT_DIR" "$DIST_NAME"

info "Portable distribution ready: $TARBALL"
