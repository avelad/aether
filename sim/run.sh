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
echo
exec ./build/aether_sim
