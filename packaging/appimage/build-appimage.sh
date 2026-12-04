#!/usr/bin/env bash
# Build TuxRGB-x86_64.AppImage with linuxdeploy + linuxdeploy-plugin-qt.
#
#   packaging/appimage/build-appimage.sh               # build, stage AppDir, make the AppImage
#   packaging/appimage/build-appimage.sh --appdir-only # stop after staging the AppDir (no downloads)
#
# Environment:
#   BUILD_DIR      build tree            (default: build-appimage)
#   APPDIR         AppDir to stage       (default: $BUILD_DIR/AppDir)
#   TOOLS_DIR      linuxdeploy cache     (default: $BUILD_DIR/tools)
#   LINUXDEPLOY, LINUXDEPLOY_PLUGIN_QT   use these tools instead of downloading them
#   OUTPUT         AppImage file name    (default: TuxRGB-x86_64.AppImage)
#   QMAKE          Qt 6 qmake            (default: qmake6, else qmake)
#
# The AppImage links against the glibc of the build system, so it only runs on systems with
# that glibc or newer. Build on the oldest distribution you want to support.
set -euo pipefail

ARCH=x86_64
REPO=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
BUILD_DIR=$(realpath -m "${BUILD_DIR:-$REPO/build-appimage}")
APPDIR=$(realpath -m "${APPDIR:-$BUILD_DIR/AppDir}")
TOOLS_DIR=$(realpath -m "${TOOLS_DIR:-$BUILD_DIR/tools}")
export OUTPUT=${OUTPUT:-TuxRGB-$ARCH.AppImage}
APPDIR_ONLY=0
[[ ${1:-} == --appdir-only ]] && APPDIR_ONLY=1

QMAKE=${QMAKE:-$(command -v qmake6 || command -v qmake || true)}
[[ -x $QMAKE ]] || { echo "error: Qt 6 qmake not found (set QMAKE)" >&2; exit 1; }
export QMAKE
QT_PLUGINS=$("$QMAKE" -query QT_INSTALL_PLUGINS)
# qmlimportscanner lives in Qt's libexec dir on most distributions
export PATH="$("$QMAKE" -query QT_INSTALL_LIBEXECS):$("$QMAKE" -query QT_INSTALL_BINS):$PATH"

echo "== Build"
cmake -S "$REPO" -B "$BUILD_DIR" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build "$BUILD_DIR"

echo "== Stage $APPDIR"
rm -rf "$APPDIR"
DESTDIR="$APPDIR" cmake --install "$BUILD_DIR"
# D-Bus activation needs a service file in a system location; inside an AppImage it would point
# at a path that does not exist, so leave it out (single instance still works over D-Bus).
rm -rf "$APPDIR/usr/share/dbus-1"

# Wayland: the platform plugin alone is not enough, the client also loads shell, decoration and
# graphics integration plugins. Copy them so their dependencies get deployed below.
WAYLAND_PLUGIN_DIRS=(wayland-shell-integration wayland-decoration-client wayland-graphics-integration-client)
mkdir -p "$APPDIR/usr/plugins"
for d in "${WAYLAND_PLUGIN_DIRS[@]}"; do
    [[ -d $QT_PLUGINS/$d ]] && cp -a "$QT_PLUGINS/$d" "$APPDIR/usr/plugins/"
done
# TLS backends (HTTPS to Home Assistant, MCP servers)
[[ -d $QT_PLUGINS/tls ]] && cp -a "$QT_PLUGINS/tls" "$APPDIR/usr/plugins/"

# PipeWire is not bundled: linuxdeploy leaves libpipewire to the system (it has to match the
# running PipeWire), and the system's library loads its own modules and SPA plugins.

if (( APPDIR_ONLY )); then
    echo "== AppDir staged in $APPDIR (--appdir-only: linuxdeploy not run)"
    exit 0
fi

echo "== linuxdeploy"
mkdir -p "$TOOLS_DIR"
fetch() {   # fetch <url> <file>: download a tool once into TOOLS_DIR
    [[ -x $2 ]] && return
    echo "downloading $1"
    curl -fL --retry 3 -o "$2.part" "$1"
    chmod +x "$2.part"
    mv "$2.part" "$2"
}
LINUXDEPLOY=${LINUXDEPLOY:-$TOOLS_DIR/linuxdeploy-$ARCH.AppImage}
LINUXDEPLOY_PLUGIN_QT=${LINUXDEPLOY_PLUGIN_QT:-$TOOLS_DIR/linuxdeploy-plugin-qt-$ARCH.AppImage}
fetch "https://github.com/linuxdeploy/linuxdeploy/releases/download/continuous/linuxdeploy-$ARCH.AppImage" "$LINUXDEPLOY"
fetch "https://github.com/linuxdeploy/linuxdeploy-plugin-qt/releases/download/continuous/linuxdeploy-plugin-qt-$ARCH.AppImage" "$LINUXDEPLOY_PLUGIN_QT"
# linuxdeploy finds plugins named linuxdeploy-plugin-<name>* next to itself or on PATH
export PATH="$(dirname "$LINUXDEPLOY_PLUGIN_QT"):$PATH"
# Containers usually have no FUSE
[[ -e /dev/fuse ]] || export APPIMAGE_EXTRACT_AND_RUN=1

# The strip inside linuxdeploy is older than the linker of current distributions and stops on
# their libraries (unknown section .relr.dyn). The distribution's libraries are stripped already.
export NO_STRIP=${NO_STRIP:-1}

export QML_SOURCES_PATHS="$REPO/qml"
export EXTRA_PLATFORM_PLUGINS="libqwayland.so"   # xcb is always deployed
# Qt < 6.7 splits the Wayland platform plugin in two
[[ -f $QT_PLUGINS/platforms/libqwayland.so ]] || EXTRA_PLATFORM_PLUGINS="libqwayland-egl.so;libqwayland-generic.so"
# offscreen: lets the app run without a display (QT_QPA_PLATFORM=offscreen), for --grab and tests
EXTRA_PLATFORM_PLUGINS+=";libqoffscreen.so"

# linuxdeploy-plugin-qt deploys every image format plugin it finds. On a desktop system that
# includes KDE's (HEIF, JPEG XL, RAW, ...) with their codec libraries, and one whose library is
# missing stops the build. Show it a plugin directory that has only the formats the app uses.
QT_PLUGINS_STAGED=$BUILD_DIR/qt-plugins
rm -rf "$QT_PLUGINS_STAGED"
mkdir -p "$QT_PLUGINS_STAGED/imageformats"
for d in "$QT_PLUGINS"/*; do
    [[ $(basename "$d") == imageformats ]] || ln -s "$d" "$QT_PLUGINS_STAGED/"
done
for f in svg gif ico jpeg; do
    [[ -f $QT_PLUGINS/imageformats/libq$f.so ]] && cp -a "$QT_PLUGINS/imageformats/libq$f.so" "$QT_PLUGINS_STAGED/imageformats/"
done
cat > "$BUILD_DIR/qmake-appimage" <<EOF
#!/bin/sh
# qmake as linuxdeploy-plugin-qt sees it: the real one, with the staged plugin directory
if [ "\$*" = "-query QT_INSTALL_PLUGINS" ]; then echo "$QT_PLUGINS_STAGED"; exit 0; fi
"$QMAKE" "\$@" | sed "s|^QT_INSTALL_PLUGINS:.*|QT_INSTALL_PLUGINS:$QT_PLUGINS_STAGED|"
EOF
chmod +x "$BUILD_DIR/qmake-appimage"
export QMAKE="$BUILD_DIR/qmake-appimage"

deps_only=()
for d in "$APPDIR"/usr/plugins/{wayland-*,tls}; do
    [[ -d $d ]] && deps_only+=(--deploy-deps-only "$d")
done

# File managers show the AppImage with a PNG icon (.DirIcon); make one from the SVG if possible.
icons=(--icon-file "$REPO/data/cz.idaddy.TuxRGB.svg")
if command -v rsvg-convert >/dev/null; then
    rsvg-convert -w 256 -h 256 "$REPO/data/cz.idaddy.TuxRGB.svg" -o "$BUILD_DIR/cz.idaddy.TuxRGB.png"
    icons+=(--icon-file "$BUILD_DIR/cz.idaddy.TuxRGB.png")
    cp "$BUILD_DIR/cz.idaddy.TuxRGB.png" "$APPDIR/.DirIcon"
fi

cd "$BUILD_DIR"
"$LINUXDEPLOY" --appdir "$APPDIR" \
    --executable "$APPDIR/usr/bin/tuxrgb" \
    --desktop-file "$REPO/packaging/cz.idaddy.TuxRGB.desktop" \
    "${icons[@]}" \
    "${deps_only[@]}" \
    --plugin qt \
    --output appimage

echo "== Done: $BUILD_DIR/$OUTPUT"
