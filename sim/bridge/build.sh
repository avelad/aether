#!/usr/bin/env bash
# Build the scan bridge that feeds the simulator this Mac's own radios.
#
# It has to be a real .app bundle launched through LaunchServices. A signed CLI
# binary with the plist embedded in its Mach-O is NOT enough — macOS TCC kills
# it with SIGABRT anyway. That was established the hard way; see the header of
# scan_bridge.swift before trying to simplify this.
set -e
cd "$(dirname "$0")"
APP="build/AetherScanBridge.app"
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS"
cp Info.plist "$APP/Contents/Info.plist"
swiftc -O scan_bridge.swift -o "$APP/Contents/MacOS/scan_bridge"
codesign --force --deep --sign - "$APP"
echo "built $APP"
