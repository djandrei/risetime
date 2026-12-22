#!/bin/sh
# Builds a Risetime AppImage for x86_64.
#
# Usage: contrib/appimage/build-appimage.sh BUILD_DIR OUTPUT_DIR
#
# Run it from the source tree, on the oldest system the AppImage should
# run on: it bundles every library but glibc and a few others that the
# system must have, so it runs only where glibc is at least as new as on
# the build system. The release AppImage is built on Ubuntu 24.04 by
# .github/workflows/appimage.yml, which lists the packages it needs.
#
# Besides the program it bundles the libsigrokdecode decoders, the
# fx2lafw firmware, the libsigrok udev rules and the Python standard
# library of the embedded interpreter, all found through pkg-config.
# linuxdeploy and its Qt plugin are downloaded into BUILD_DIR/tools,
# pinned and checked by SHA-256.

set -eu

if [ $# -ne 2 ]; then
	echo "usage: $0 BUILD_DIR OUTPUT_DIR" >&2
	exit 2
fi

SRC=$(pwd)
mkdir -p "$1" "$2"
BUILD=$(cd "$1" && pwd)
OUT=$(cd "$2" && pwd)
APPDIR=$BUILD/AppDir
TOOLS=$BUILD/tools

if [ ! -f "$SRC/contrib/appimage/AppRun" ]; then
	echo "run this from the Risetime source tree" >&2
	exit 2
fi

LINUXDEPLOY_URL=https://github.com/linuxdeploy/linuxdeploy/releases/download/1-alpha-20251107-1/linuxdeploy-x86_64.AppImage
LINUXDEPLOY_SHA256=c20cd71e3a4e3b80c3483cef793cda3f4e990aca14014d23c544ca3ce1270b4d
QT_PLUGIN_URL=https://github.com/linuxdeploy/linuxdeploy-plugin-qt/releases/download/1-alpha-20250213-1/linuxdeploy-plugin-qt-x86_64.AppImage
QT_PLUGIN_SHA256=15106be885c1c48a021198e7e1e9a48ce9d02a86dd0a1848f00bdbf3c1c92724

fetch() { # url sha256 file
	if [ ! -f "$3" ]; then
		curl -sSfL -o "$3.part" "$1"
		mv "$3.part" "$3"
	fi
	echo "$2  $3" | sha256sum -c --quiet -
	chmod +x "$3"
}

mkdir -p "$TOOLS"
fetch "$LINUXDEPLOY_URL" "$LINUXDEPLOY_SHA256" "$TOOLS/linuxdeploy-x86_64.AppImage"
fetch "$QT_PLUGIN_URL" "$QT_PLUGIN_SHA256" "$TOOLS/linuxdeploy-plugin-qt-x86_64.AppImage"

# The version in the file name: 0.1.0 on the tag risetime-0.1.0,
# 0.1.0-3-g1234567 three commits after it.
VERSION=$(git -C "$SRC" describe --tags --match 'risetime-*' --always 2>/dev/null || echo unknown)
VERSION=${VERSION#risetime-}

# Build and install into the AppDir.
cmake -S "$SRC" -B "$BUILD/cmake" \
	-DCMAKE_BUILD_TYPE=RelWithDebInfo \
	-DCMAKE_INSTALL_PREFIX=/usr \
	-DENABLE_DSL=ON \
	-DENABLE_AUTOMATION=ON \
	-DENABLE_TESTS=OFF \
	-DDISABLE_WERROR=ON
cmake --build "$BUILD/cmake" -j"$(nproc)"
rm -rf "$APPDIR"
DESTDIR=$APPDIR cmake --install "$BUILD/cmake" --strip

# The libsigrokdecode decoders, the fx2lafw firmware and the udev rules.
SRD_PREFIX=$(pkg-config --variable=prefix libsigrokdecode)
SR_PREFIX=$(pkg-config --variable=prefix libsigrok)
mkdir -p "$APPDIR/usr/share/libsigrokdecode" "$APPDIR/usr/share/sigrok-firmware"
cp -r "$SRD_PREFIX/share/libsigrokdecode/decoders" "$APPDIR/usr/share/libsigrokdecode/"
cp "$SR_PREFIX"/share/sigrok-firmware/fx2lafw-*.fw "$APPDIR/usr/share/sigrok-firmware/"
for rules in "$SR_PREFIX/lib/udev/rules.d" /usr/lib/udev/rules.d /lib/udev/rules.d; do
	if [ -f "$rules/60-libsigrok.rules" ]; then
		cp "$rules"/6?-libsigrok*.rules "$APPDIR/usr/lib/udev/rules.d/"
		break
	fi
done
if [ ! -f "$APPDIR/usr/lib/udev/rules.d/60-libsigrok.rules" ]; then
	echo "60-libsigrok.rules not found" >&2
	exit 1
fi

# The standard library of the Python that libsigrokdecode embeds,
# without tests, tools and the system's own packages.
PYVER=$(pkg-config --modversion python3-embed)
PYLIB=/usr/lib/python$PYVER
if [ ! -f "$PYLIB/os.py" ]; then
	echo "the Python $PYVER standard library is not in $PYLIB" >&2
	exit 1
fi
mkdir -p "$APPDIR/usr/lib"
cp -a "$PYLIB" "$APPDIR/usr/lib/"
(
	cd "$APPDIR/usr/lib/python$PYVER"
	rm -rf test idlelib tkinter turtledemo ensurepip lib2to3 pydoc_data \
		site-packages dist-packages config-* sitecustomize.py EXTERNALLY-MANAGED
)

# Compile the Python files: the AppImage is read-only, so they would
# otherwise be compiled again at every start.
"python$PYVER" -m compileall -q -j0 \
	"$APPDIR/usr/lib/python$PYVER" \
	"$APPDIR/usr/share/libsigrokdecode/decoders" \
	"$APPDIR/usr/share/risetime/decoders" \
	"$APPDIR/usr/share/risetime/decoder-lib" \
	"$APPDIR/usr/share/risetime/extensions" 2>/dev/null

# Bundle the libraries. The Python extension modules and the private
# DreamSourceLab library are not linked by the program directly.
cp "$SRC/contrib/appimage/AppRun" "$BUILD/AppRun"
chmod +x "$BUILD/AppRun"
QMAKE=${QMAKE:-$(command -v qmake6 || echo /usr/lib/qt6/bin/qmake)}
export QMAKE
export EXTRA_PLATFORM_PLUGINS=libqoffscreen.so
export NO_STRIP=1
export LDAI_OUTPUT="risetime-$VERSION-x86_64.AppImage"
export APPIMAGE_EXTRACT_AND_RUN=1
cd "$OUT"
"$TOOLS/linuxdeploy-x86_64.AppImage" \
	--appdir "$APPDIR" \
	--desktop-file "$APPDIR/usr/share/applications/org.risetime.Risetime.desktop" \
	--icon-file "$APPDIR/usr/share/icons/hicolor/scalable/apps/risetime.svg" \
	--custom-apprun "$BUILD/AppRun" \
	--deploy-deps-only "$APPDIR/usr/lib/python$PYVER/lib-dynload" \
	--deploy-deps-only "$APPDIR/usr/lib/x86_64-linux-gnu/risetime" \
	--plugin qt \
	--output appimage

echo "$OUT/$LDAI_OUTPUT"
