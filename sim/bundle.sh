#!/usr/bin/env bash
# Wrap the built simulator in an .app, so macOS will let it use the camera.
#
# TCC grants camera access only to a LaunchServices-launched bundle with a usage
# description. A plain binary is refused BEFORE the user is asked — the request
# returns "not determined" and the session then runs delivering nothing, which
# is a black viewfinder with no error. This project already learned that with
# the Bluetooth bridge (sim/bridge/build.sh); this is the same fix.
#
# The bundle is only for interactive use. Every automated path — --shot, --smoke,
# --story, the UI harness — keeps running ./build/aether_sim directly, because a
# bundle launched by `open` gives back no stdout and takes no arguments.
set -euo pipefail
cd "$(dirname "$0")"
APP="build/Aether.app"
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
cp build/aether_sim "$APP/Contents/MacOS/aether_sim"

# LaunchServices starts a bundle with cwd=/, and the simulator resolves
# /sdcard, /store and its NVS relative to sim/. A three-line launcher puts it
# where it expects to be; the bundle is still what TCC sees.
cat > "$APP/Contents/MacOS/Aether" <<'LAUNCH'
#!/bin/sh
cd "$(cd "$(dirname "$0")/../../../.." && pwd)" || exit 1
exec "$(dirname "$0")/aether_sim" "$@"
LAUNCH
chmod +x "$APP/Contents/MacOS/Aether"
cp Info.plist "$APP/Contents/Info.plist"
# Ad-hoc signature: TCC keys its record to the code signature, so an unsigned
# bundle is asked afresh every launch and never remembered.
codesign --force --sign - "$APP" >/dev/null 2>&1 || true
echo "$APP"
