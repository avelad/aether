#!/usr/bin/env bash
# Build and run the Aether UI on this machine. Needs SDL2 (brew install sdl2).
#
# What this proves and what it does not is in docs/SIMULATOR.md. The short
# version: layout and logic, yes. Performance, memory and whether it works with
# a thumb, no -- those stay hardware questions.
set -e
cd "$(dirname "$0")"
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug >/dev/null
cmake --build build -j"$(sysctl -n hw.ncpu 2>/dev/null || nproc)"

# The scanner apps read this Mac's own Wi-Fi and Bluetooth through the bridge.
# It must be an .app launched by LaunchServices — see sim/bridge/build.sh.
# Without it the scanners simply show nothing, which is what they should do.
BRIDGE="bridge/build/AetherScanBridge.app"
if [ ! -d "$BRIDGE" ]; then ./bridge/build.sh >/dev/null; fi
pgrep -f AetherScanBridge >/dev/null || open -a "$PWD/$BRIDGE"

# The camera needs an app bundle: macOS refuses a terminal-launched binary
# before it even asks the user. Everything else — including the whole test
# harness — runs the plain binary, because a bundle gives back no stdout.
#
#   sim/bundle.sh                       build build/Aether.app
#   open -a "$PWD/build/Aether.app"     run it, answer the camera prompt once
#
# Speaker and microphone need none of this; they work from here.

echo
# "$@" matters: without it every flag was silently dropped and the interactive
# window opened instead, so `run.sh --shot ...` looked like a check that ran and
# produced nothing. A harness that silently does nothing is worse than none.
exec ./build/aether_sim "$@"
