#!/usr/bin/env bash
# Aether multi-target build wrapper.
#
#   ./build.sh                     # defaults to t_display_p4, runs `build`
#   ./build.sh t_display_p4_air    # AIR target
#   ./build.sh t_display_p4 flash monitor
#
# Requires an activated ESP-IDF 5.5.4 environment (`. $IDF_PATH/export.sh`).
set -euo pipefail

TARGET="${1:-t_display_p4}"
case "$TARGET" in
  t_display_p4|t_display_p4_air) shift || true ;;
  *) # no target given; treat all args as idf.py args on the default target
     TARGET="t_display_p4" ;;
esac

ACTION=("$@")
[ ${#ACTION[@]} -eq 0 ] && ACTION=(build)

exec idf.py \
  -B "build_${TARGET}" \
  -D SDKCONFIG="sdkconfig.${TARGET}" \
  -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.${TARGET}" \
  set-target esp32p4 \
  "${ACTION[@]}"
