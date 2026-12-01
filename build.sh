#!/bin/bash
# Builds build/FNV Mod Manager.app (needs the Xcode command line tools, macOS 14 or later).
set -e
cd "$(dirname "$0")"
swift build -c release
APP="build/FNV Mod Manager.app"
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
cp .build/release/FNVModManager "$APP/Contents/MacOS/FNV Mod Manager"
# The LOD generator the Generate LOD button runs: built from the fnv-lodgen project when it is beside this one
# (github.com/bmbowdish/fnv-lodgen; GPL-3.0-or-later, a separate program this app only starts).
if [ -f ../fnv-lodgen/Makefile ]; then
  if make -C ../fnv-lodgen >/dev/null; then cp ../fnv-lodgen/fnv-lodgen "$APP/Contents/Resources/fnv-lodgen"; fi
fi
# The app's icon: AppIcon.png beside this script (1024 x 1024), if there is one. It is not part of the repository.
ICON_KEY=""
if [ -f AppIcon.png ]; then
  SET="build/AppIcon.iconset"; rm -rf "$SET"; mkdir -p "$SET"
  for s in 16 32 128 256 512; do
    sips -z $s $s AppIcon.png --out "$SET/icon_${s}x${s}.png" >/dev/null
    sips -z $((s * 2)) $((s * 2)) AppIcon.png --out "$SET/icon_${s}x${s}@2x.png" >/dev/null
  done
  iconutil -c icns "$SET" -o "$APP/Contents/Resources/AppIcon.icns" && ICON_KEY="    <key>CFBundleIconFile</key><string>AppIcon</string>"
  rm -rf "$SET"
fi
cat > "$APP/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleName</key><string>FNV Mod Manager</string>
    <key>CFBundleDisplayName</key><string>FNV Mod Manager</string>
    <key>CFBundleIdentifier</key><string>com.bmbowdish.fnv-mac-mod-manager</string>
    <key>CFBundleExecutable</key><string>FNV Mod Manager</string>
    <key>CFBundlePackageType</key><string>APPL</string>
    <key>CFBundleShortVersionString</key><string>0.1</string>
    <key>CFBundleVersion</key><string>1</string>
    <key>LSMinimumSystemVersion</key><string>14.0</string>
    <key>NSHighResolutionCapable</key><true/>
    <key>NSPrincipalClass</key><string>NSApplication</string>
$ICON_KEY
</dict>
</plist>
PLIST
codesign --force --sign - "$APP" >/dev/null 2>&1 || true
echo "built $APP"
