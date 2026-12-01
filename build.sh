#!/bin/bash
# Builds build/FNV Mod Manager.app (needs the Xcode command line tools, macOS 14 or later).
set -e
cd "$(dirname "$0")"
swift build -c release
APP="build/FNV Mod Manager.app"
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
cp .build/release/FNVModManager "$APP/Contents/MacOS/FNV Mod Manager"
cat > "$APP/Contents/Info.plist" <<'PLIST'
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
</dict>
</plist>
PLIST
codesign --force --sign - "$APP" >/dev/null 2>&1 || true
echo "built $APP"
