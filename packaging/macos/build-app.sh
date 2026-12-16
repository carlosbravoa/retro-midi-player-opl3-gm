#!/usr/bin/env bash
# build-app.sh — wrap the player in a macOS application bundle.
#
#   packaging/macos/build-app.sh          build the player, then the .app
#   packaging/macos/build-app.sh fast     reuse the already-built player
#
# Produces: build/macos/OPL3 RetroWave MIDI Player.app
#
# The bundle is self-contained: SDL2 (and, when Homebrew's SDL2 is sdl2-compat,
# the SDL3 it loads at run time) is copied into Contents/Frameworks, so the app
# runs on a Mac without Homebrew. It is ad-hoc signed, not notarized: on another
# Mac, right-click > Open the first time.

set -euo pipefail

[ "$(uname -s)" = "Darwin" ] || { echo "ERROR: macOS only." >&2; exit 1; }

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT"

APP_NAME="OPL3 RetroWave MIDI Player"
EXE="opl3-rw-midi-player"
BUNDLE_ID="io.github.carlosbravoa.retro-midi-player-opl3-gm"
ICON_PNG="$ROOT/snap/gui/retro-midi-player-opl3-gm.png"
OUT="$ROOT/build/macos"
APP="$OUT/$APP_NAME.app"
VERSION="$(sed -n "s/^version: *'\(.*\)'.*/\1/p" snap/snapcraft.yaml | head -n1)"
VERSION="${VERSION:-0.0.0}"

# ── 1. The player itself ──────────────────────────────────────────────────────
if [ "${1:-}" != "fast" ] || [ ! -x "$ROOT/$EXE" ]; then
    ./build.sh
fi

# ── 2. Bundle skeleton ────────────────────────────────────────────────────────
echo ">>> Assembling $APP_NAME.app ($VERSION)..."
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Frameworks" "$APP/Contents/Resources"
cp "$ROOT/$EXE" "$APP/Contents/MacOS/$EXE"

cat > "$APP/Contents/Info.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleName</key>               <string>$APP_NAME</string>
    <key>CFBundleDisplayName</key>        <string>$APP_NAME</string>
    <key>CFBundleIdentifier</key>         <string>$BUNDLE_ID</string>
    <key>CFBundleExecutable</key>         <string>$EXE</string>
    <key>CFBundleIconFile</key>           <string>AppIcon</string>
    <key>CFBundlePackageType</key>        <string>APPL</string>
    <key>CFBundleInfoDictionaryVersion</key> <string>6.0</string>
    <key>CFBundleShortVersionString</key> <string>$VERSION</string>
    <key>CFBundleVersion</key>            <string>$VERSION</string>
    <key>LSApplicationCategoryType</key>  <string>public.app-category.music</string>
    <key>NSHighResolutionCapable</key>    <true/>
    <!-- MIDI files and folders can be opened with, or dropped on, the app. -->
    <key>CFBundleDocumentTypes</key>
    <array>
        <dict>
            <key>CFBundleTypeName</key>   <string>MIDI file</string>
            <key>CFBundleTypeRole</key>   <string>Viewer</string>
            <key>LSHandlerRank</key>      <string>Alternate</string>
            <key>LSItemContentTypes</key>
            <array><string>public.midi-audio</string></array>
            <key>CFBundleTypeExtensions</key>
            <array><string>mid</string><string>midi</string><string>kar</string><string>rmi</string></array>
        </dict>
        <dict>
            <key>CFBundleTypeName</key>   <string>Folder</string>
            <key>CFBundleTypeRole</key>   <string>Viewer</string>
            <key>LSHandlerRank</key>      <string>None</string>
            <key>LSItemContentTypes</key>
            <array><string>public.folder</string></array>
        </dict>
    </array>
</dict>
</plist>
EOF

# ── 3. Icon (.icns from the 256 px PNG) ───────────────────────────────────────
ICONSET="$OUT/AppIcon.iconset"
rm -rf "$ICONSET"; mkdir -p "$ICONSET"
for s in 16 32 128 256; do
    sips -z "$s" "$s" "$ICON_PNG" --out "$ICONSET/icon_${s}x${s}.png" >/dev/null
done
sips -z 32 32   "$ICON_PNG" --out "$ICONSET/icon_16x16@2x.png"   >/dev/null
sips -z 64 64   "$ICON_PNG" --out "$ICONSET/icon_32x32@2x.png"   >/dev/null
sips -z 256 256 "$ICON_PNG" --out "$ICONSET/icon_128x128@2x.png" >/dev/null
iconutil -c icns "$ICONSET" -o "$APP/Contents/Resources/AppIcon.icns"
rm -rf "$ICONSET"

# ── 4. Bundle SDL ─────────────────────────────────────────────────────────────
BIN="$APP/Contents/MacOS/$EXE"
FW="$APP/Contents/Frameworks"
SDL2_REF="$(otool -L "$BIN" | awk '/libSDL2/ { print $1; exit }')"
if [ -n "$SDL2_REF" ]; then
    SDL2_NAME="$(basename "$SDL2_REF")"
    cp -L "$SDL2_REF" "$FW/$SDL2_NAME"
    chmod u+w "$FW/$SDL2_NAME"
    install_name_tool -id "@rpath/$SDL2_NAME" "$FW/$SDL2_NAME"
    install_name_tool -change "$SDL2_REF" "@executable_path/../Frameworks/$SDL2_NAME" "$BIN"

    # sdl2-compat is a thin shim that dlopen()s SDL3; one of the places it
    # looks is "@loader_path/libSDL3.dylib", i.e. right beside itself.
    if strings "$FW/$SDL2_NAME" | grep -q '@loader_path/libSDL3.dylib'; then
        SDL3_DIR="$(pkg-config --variable=libdir sdl3 2>/dev/null || true)"
        [ -f "$SDL3_DIR/libSDL3.dylib" ] || SDL3_DIR="$(brew --prefix sdl3 2>/dev/null)/lib"
        if [ ! -f "$SDL3_DIR/libSDL3.dylib" ]; then
            echo "ERROR: SDL2 here is sdl2-compat, but libSDL3.dylib was not found." >&2
            exit 1
        fi
        cp -L "$SDL3_DIR/libSDL3.dylib" "$FW/libSDL3.dylib"
        chmod u+w "$FW/libSDL3.dylib"
        install_name_tool -id "@rpath/libSDL3.dylib" "$FW/libSDL3.dylib"
    fi
else
    echo ">>> SDL2 is linked statically or as a framework: nothing to bundle"
fi

# Anything else that isn't part of macOS would break on a Mac without Homebrew.
for f in "$BIN" "$FW"/*.dylib; do
    [ -e "$f" ] || continue
    if otool -L "$f" | tail -n +2 | awk '{ print $1 }' \
         | grep -Ev '^(/System/|/usr/lib/|@rpath/|@executable_path/|@loader_path/)' ; then
        echo "WARNING: $(basename "$f") still refers to the non-system libraries above" >&2
    fi
done

# ── 5. Sign (ad hoc; required on Apple Silicon after editing the binaries) ────
codesign --force --sign - "$FW"/*.dylib 2>/dev/null || true
codesign --force --sign - "$APP"

echo ""
echo ">>> Done: $APP"
echo "    open \"$APP\"        # or drag it to /Applications"
