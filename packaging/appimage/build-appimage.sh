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

# PipeWire: libpipewire itself is deployed as a dependency of the binary, but a client context
# also loads modules and SPA plugins from fixed paths. Bundle what a client needs and point
# PipeWire at them, so the bundled library never mixes with another version's plugins.
PW_MODULE_DIR=$(pkg-config --variable=moduledir libpipewire-0.3 2>/dev/null || echo /usr/lib/pipewire-0.3)
SPA_DIR=$(pkg-config --variable=plugindir libspa-0.2 2>/dev/null || echo /usr/lib/spa-0.2)
PW_CONF_DIR=$(pkg-config --variable=prefix libpipewire-0.3 2>/dev/null || echo /usr)/share/pipewire
mkdir -p "$APPDIR/usr/lib/pipewire-0.3" "$APPDIR/usr/lib/spa-0.2" "$APPDIR/usr/share/pipewire"
for m in protocol-native client-node client-device adapter metadata session-manager rt; do
    f="$PW_MODULE_DIR/libpipewire-module-$m.so"
    [[ -f $f ]] && cp -a "$f" "$APPDIR/usr/lib/pipewire-0.3/"
done
for d in support videoconvert; do
    [[ -d $SPA_DIR/$d ]] && cp -a "$SPA_DIR/$d" "$APPDIR/usr/lib/spa-0.2/"
done
[[ -f $PW_CONF_DIR/client.conf ]] && cp -a "$PW_CONF_DIR/client.conf" "$APPDIR/usr/share/pipewire/"
mkdir -p "$APPDIR/apprun-hooks"
cat > "$APPDIR/apprun-hooks/tuxrgb-pipewire.sh" <<'EOF'
# Use the PipeWire client modules and SPA plugins bundled with the AppImage.
export PIPEWIRE_MODULE_DIR="$APPDIR/usr/lib/pipewire-0.3"
export SPA_PLUGIN_DIR="$APPDIR/usr/lib/spa-0.2"
export PIPEWIRE_CONFIG_DIR="$APPDIR/usr/share/pipewire"
EOF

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

export QML_SOURCES_PATHS="$REPO/qml"
export EXTRA_PLATFORM_PLUGINS="libqwayland.so"   # xcb is always deployed
# Qt < 6.7 splits the Wayland platform plugin in two
[[ -f $QT_PLUGINS/platforms/libqwayland.so ]] || EXTRA_PLATFORM_PLUGINS="libqwayland-egl.so;libqwayland-generic.so"

deps_only=()
for d in "$APPDIR"/usr/plugins/{wayland-*,tls} "$APPDIR/usr/lib/pipewire-0.3" "$APPDIR"/usr/lib/spa-0.2/*; do
    [[ -d $d ]] && deps_only+=(--deploy-deps-only "$d")
done

cd "$BUILD_DIR"
"$LINUXDEPLOY" --appdir "$APPDIR" \
    --executable "$APPDIR/usr/bin/tuxrgb" \
    --desktop-file "$REPO/packaging/cz.idaddy.TuxRGB.desktop" \
    --icon-file "$REPO/data/cz.idaddy.TuxRGB.svg" \
    "${deps_only[@]}" \
    --plugin qt \
    --output appimage

echo "== Done: $BUILD_DIR/$OUTPUT"
