#!/usr/bin/env bash
# Run every UI scenario and check it against what it looked like last time.
#
# Everything visual in this project has been verified by a human looking at a
# PNG. That finds what green tests cannot — ragged columns, an icon drawn as a
# blank square, a control centre that does not fit landscape — and it catches
# none of them a second time.
#
#   test/ui/run.sh            check against test/ui/golden/
#   test/ui/run.sh --update   accept what it looks like now as the new golden
#
# A scenario with no golden image yet is recorded, not failed: adding one should
# not mean editing two files.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$ROOT"

UPDATE=0; [ "${1:-}" = "--update" ] && UPDATE=1
# The simulator resolves /sdcard, /store and its NVS relative to its working
# directory. The scenarios and the story get their own directory and a fixed
# NVS (scenarios-nvs.txt), with the card and store passed in explicitly.
SIM="$ROOT/sim/build/aether_sim"
GOLD="$ROOT/test/ui/golden"
OUT=$(mktemp -d)
[ -x "$SIM" ] || { echo "build the simulator first: cd sim && ./run.sh --smoke"; exit 1; }

# Pinned to the TFT on purpose.
#
# The two panels are different sizes (540x1168 vs 568x1232), so the golden
# images belong to one of them or they mean nothing. Pinning here also splits
# the coverage usefully: the interactive simulator defaults to the AMOLED, so
# the panel a person looks at and the panel CI compares are not the same one.
# Change this and every golden has to be re-recorded.
export AETHER_PANEL=tft

# A scenario that hangs must be a failure, not a stuck terminal.
#
# Twice now a single LVGL refresh has failed to return -- a scaled encoded JPEG
# in Music's cover art, then the same thing in the Gallery viewer -- and the
# only symptom either time was a simulator that had to be killed by hand. The
# suite has no business inheriting that: 60 s is a dozen times the slowest
# scenario here, so anything past it is hung, not slow. The suites that walk
# every page (settings, clocks, maps) take minutes and set their own limit.
SIM_TIMEOUT=${SIM_TIMEOUT:-60}

run_sim() {                                  # prints output, returns 124 if hung
  local out rc
  out=$(mktemp)
  ( "$@" >"$out" 2>&1 ) &
  local p=$!
  # >/dev/null on the watchdog is not tidiness. This runs inside $( ), and a
  # command substitution does not return until every process holding the pipe
  # has closed it -- so a watchdog that inherits stdout makes each scenario wait
  # out the full timeout even when the simulator finished in five seconds.
  ( sleep "$SIM_TIMEOUT"; kill -9 $p 2>/dev/null ) >/dev/null 2>&1 &
  local w=$!
  wait $p; rc=$?
  kill $w 2>/dev/null; wait $w 2>/dev/null
  cat "$out"; rm -f "$out"
  # To stderr: callers capture stdout and show only the lines they grep for, so
  # a killed suite would otherwise count as a failure and never say why.
  if [ $rc -eq 137 ]; then
    echo "  HUNG $2 — killed after ${SIM_TIMEOUT}s" >&2
    return 124
  fi
  return $rc
}

# The same, in a folder of its own: a copy of the sample card, an empty store
# and fixed settings, so that no test reads or writes a developer's sim_nvs.txt.
run_apart() {
  local dir rc
  dir=$(mktemp -d)
  mkdir -p "$dir/store"
  cp -R "$ROOT/sim/sdcard" "$dir/sdcard"
  cp "$ROOT/test/ui/maps-nvs.txt" "$dir/sim_nvs.txt"
  ( cd "$dir" && AETHER_SIM_SD="$dir/sdcard" AETHER_SIM_STORE="$dir/store" run_sim "$SIM" "$@" )
  rc=$?
  rm -rf "$dir"
  return $rc
}

pass=0 fail=0 new=0 hung=0
while IFS='|' read -r name feed app flags expect; do
  # Comments first: xargs trims, and an apostrophe in a comment's prose is an
  # unterminated quote to it.
  case "${name#"${name%%[![:space:]]*}"}" in \#*) continue;; esac
  name=$(echo "$name" | xargs); [ -z "$name" ] && continue
  feed=$(echo "$feed" | xargs); app=$(echo "$app" | xargs)
  flags=$(echo "$flags" | xargs); expect=$(echo "$expect" | xargs)

  if [ "$feed" = "-" ]; then unset AETHER_SCAN_FEED
  else export AETHER_SCAN_FEED="$ROOT/test/ui/feeds/$feed.txt"; fi

  ref="$GOLD/$name.bmp"; shot="$OUT/$name.bmp"
  cmp_arg=""; [ -f "$ref" ] && [ $UPDATE -eq 0 ] && cmp_arg="--compare $ref"
  # A FIXED STATE, NOT WHOEVER RAN THE SIMULATOR LAST. These ran in sim/, on
  # its sim_nvs.txt and store -- a developer's own settings, ignored by git --
  # so a language or an airplane-mode switch flipped by hand failed the
  # goldens. Each scenario starts from scenarios-nvs.txt (the state the goldens
  # were recorded in) and an empty store, as a fresh clone has.
  SCN="$OUT/run-$name"; mkdir -p "$SCN/store"
  cp "$ROOT/test/ui/scenarios-nvs.txt" "$SCN/sim_nvs.txt"
  # shellcheck disable=SC2086
  got=$(cd "$SCN" && AETHER_SIM_SD="$ROOT/sim/sdcard" AETHER_SIM_STORE="$SCN/store" \
        run_sim "$SIM" --shot "$app" "$shot" $flags $cmp_arg)
  if [ $? -eq 124 ]; then
    printf '  \033[31mHUNG\033[0m %s — no frame in %ss (killed)\n' "$name" "$SIM_TIMEOUT"
    fail=$((fail+1)); hung=$((hung+1)); continue
  fi

  bad=""
  for kv in $expect; do
    k=${kv%%=*}; v=${kv#*=}
    case "$k" in
      showing)  echo "$got" | grep -q "showing $v)" || bad="$bad showing(want $v)";;
      depth)    echo "$got" | grep -q "view depth $v," || bad="$bad depth(want $v)";;
      aircraft) echo "$got" | grep -q "aircraft $v$" || bad="$bad aircraft(want $v)";;
      compare)
        pct=$(echo "$got" | sed -n 's/.*differ (\([0-9.]*\)%).*/\1/p')
        [ -n "$pct" ] && awk "BEGIN{exit !($pct > $v)}" && bad="$bad pixels($pct% > $v%)";;
    esac
  done

  if [ ! -f "$ref" ] || [ $UPDATE -eq 1 ]; then
    mkdir -p "$GOLD"; cp "$shot" "$ref"
    [ -z "$bad" ] && { printf '  \033[33mrec\033[0m  %s\n' "$name"; new=$((new+1)); } \
                  || { printf '  \033[31mFAIL\033[0m %s —%s\n' "$name" "$bad"; fail=$((fail+1)); }
  elif [ -z "$bad" ]; then
    printf '  \033[32mok\033[0m   %s\n' "$name"; pass=$((pass+1))
  else
    printf '  \033[31mFAIL\033[0m %s —%s\n' "$name" "$bad"; fail=$((fail+1))
    cp "$shot" "/tmp/ui-fail-$name.bmp"
    echo "       what it looks like now: /tmp/ui-fail-$name.bmp"
  fi
done < test/ui/scenarios.txt

rm -rf "$OUT"

# Button-entry and font-port regressions are assertions, not pixel goldens.
# Run once, retain its exit code, and use the same watchdog as the scenarios.
echo
echo "calculator and simulator typography:"
calc_log=$(run_apart --test-calculator)
calc_rc=$?
echo "$calc_log" | grep -E '^  |^E harness:|^calculator:'
[ "$calc_rc" -eq 0 ] || fail=$((fail+1))

echo
echo "virtual list bounds and direct jumps:"
list_log=$(run_apart --test-os-list)
list_rc=$?
echo "$list_log" | grep -E '^I os-list:|^E os-list:|^E harness:'
[ "$list_rc" -eq 0 ] || fail=$((fail+1))

echo
echo "Gallery and shared image workers on both panels:"
gallery_log=$(python3 "$ROOT/test/host/run_gallery.py")
gallery_rc=$?
echo "$gallery_log" | grep -E '^  |^E harness:|^gallery:|^images:'
[ "$gallery_rc" -eq 0 ] || fail=$((fail+1))

echo
echo "Music catalog, player and native Back on both panels:"
music_log=$(python3 "$ROOT/test/host/run_music.py")
music_rc=$?
echo "$music_log" | grep -E '^  |^E harness:|^Music:'
[ "$music_rc" -eq 0 ] || fail=$((fail+1))

echo
echo "Now-playing touch seeks on both panels:"
seek_log=$(python3 "$ROOT/test/host/run_nowplaying_seek.py")
seek_rc=$?
echo "$seek_log" | grep -E '^  |^E harness:|^Now-playing seek:'
[ "$seek_rc" -eq 0 ] || fail=$((fail+1))

echo
echo "Files navigation, mutations and media handoffs on both panels:"
files_log=$(python3 "$ROOT/test/host/run_files.py")
files_rc=$?
echo "$files_log" | grep -E '^  |^E harness:|^Files:'
[ "$files_rc" -eq 0 ] || fail=$((fail+1))

echo
echo "Notes keeps every byte it does not change, on both panels:"
notes_log=$(python3 "$ROOT/test/host/run_notes.py")
notes_rc=$?
echo "$notes_log" | grep -E '^  |^Notes:'
[ "$notes_rc" -eq 0 ] || fail=$((fail+1))

echo
echo "Volume keys, lateral panel and control centre on the three boards:"
for board in v1 v2 air; do
  volume_log=$(AETHER_SIM_BOARD=$board AETHER_SCAN_FEED=/nonexistent-volume-test run_apart --test-volume)
  volume_rc=$?
  echo "$volume_log" | grep -E 'FAIL|^volume:' | sed "s/^/  $board: /"
  [ "$volume_rc" -eq 0 ] || fail=$((fail+1))
done

echo
echo "Files scroll does not activate a row:"
FILES_SCROLL_OUT=$(mktemp -d /tmp/aether-ui-files-scroll.XXXXXX)
mkdir -p "$FILES_SCROLL_OUT/sdcard"
cp "$ROOT/test/ui/maps-nvs.txt" "$FILES_SCROLL_OUT/sim_nvs.txt"
for n in $(seq -w 1 120); do touch "$FILES_SCROLL_OUT/sdcard/file-$n.txt"; done
files_drag_log=$(cd "$FILES_SCROLL_OUT" && SDL_VIDEODRIVER=dummy \
  AETHER_SIM_SD="$FILES_SCROLL_OUT/sdcard" run_sim "$SIM" \
  --shot files "$FILES_SCROLL_OUT/drag.bmp" --drag 300,900,300,260,0 \
  --tap 250,500,400)
files_drag_rc=$?
files_short_log=$(cd "$FILES_SCROLL_OUT" && SDL_VIDEODRIVER=dummy \
  AETHER_SIM_SD="$FILES_SCROLL_OUT/sdcard" run_sim "$SIM" \
  --shot files "$FILES_SCROLL_OUT/short.bmp" --drag 250,500,250,486,400)
files_short_rc=$?
files_tap_log=$(cd "$FILES_SCROLL_OUT" && SDL_VIDEODRIVER=dummy \
  AETHER_SIM_SD="$FILES_SCROLL_OUT/sdcard" run_sim "$SIM" \
  --shot files "$FILES_SCROLL_OUT/tap.bmp" --tap 250,500,400)
files_tap_rc=$?
echo "$files_drag_log" | grep '^I shot: files ->'
echo "$files_short_log" | grep '^I shot: files ->'
echo "$files_tap_log" | grep '^I shot: files ->'
[ "$files_drag_rc" -eq 0 ] && echo "$files_drag_log" | grep -q 'view depth 1, showing files' || fail=$((fail+1))
[ "$files_short_rc" -eq 0 ] && echo "$files_short_log" | grep -q 'view depth 1, showing files' || fail=$((fail+1))
[ "$files_tap_rc" -eq 0 ] && echo "$files_tap_log" | grep -q 'view depth 2, showing files' || fail=$((fail+1))
rm -rf "$FILES_SCROLL_OUT"

echo
echo "Remote ID:"
rid_log=$(AETHER_SCAN_FEED=/nonexistent-remoteid-test \
  AETHER_REMOTEID_TEST_FEED="$ROOT/test/ui/feeds/two.txt" run_apart --test-remoteid)
rid_rc=$?
echo "$rid_log" | grep -E '^  |^E harness:|^remoteid:'
[ "$rid_rc" -eq 0 ] || fail=$((fail+1))

echo
echo "Traffic GPS:"
for panel in amoled tft; do
  TRAFFIC_OUT=$(mktemp -d)
  mkdir -p "$TRAFFIC_OUT/sdcard" "$TRAFFIC_OUT/store"
  cp "$ROOT/test/ui/maps-nvs.txt" "$TRAFFIC_OUT/sim_nvs.txt"
  traffic_log=$(cd "$TRAFFIC_OUT" && AETHER_PANEL="$panel" \
    AETHER_SIM_SD="$TRAFFIC_OUT/sdcard" AETHER_SIM_STORE="$TRAFFIC_OUT/store" \
    AETHER_SCAN_FEED=/nonexistent-traffic-test run_sim "$SIM" --test-traffic)
  traffic_rc=$?
  echo "$traffic_log" | grep -E '^  |^E harness:|^traffic:'
  [ "$traffic_rc" -eq 0 ] || fail=$((fail+1))
  rm -rf "$TRAFFIC_OUT"
done

echo
echo "lock and optional keyboard:"
lock_log=$(AETHER_SCAN_FEED=/nonexistent-lock-test run_apart --test-lock)
lock_rc=$?
echo "$lock_log" | grep -E '^  |^E harness:|^lock:'
[ "$lock_rc" -eq 0 ] || fail=$((fail+1))

echo
echo "the radio API (os_rf.h) on the simulator's radios:"
RF_OUT=$(mktemp -d)
rf_log=$(cd "$RF_OUT" && AETHER_SCAN_FEED=/nonexistent-rf-test run_sim "$SIM" --test-rf)
rf_rc=$?
echo "$rf_log" | grep -E '^  |^E harness:|^rf:'
[ "$rf_rc" -eq 0 ] || fail=$((fail+1))
rm -rf "$RF_OUT"

echo
echo "settings sections, pointer navigation and rotation:"
SETTINGS_OUT=$(mktemp -d /tmp/aether-ui-settings.XXXXXX)
mkdir -p "$SETTINGS_OUT/sim/store" "$SETTINGS_OUT/sdcard"
cp "$ROOT/test/ui/maps-nvs.txt" "$SETTINGS_OUT/sim_nvs.txt"
for settings_panel in tft amoled; do
  settings_log=$(cd "$SETTINGS_OUT" && AETHER_PANEL="$settings_panel" \
    AETHER_SIM_SD="$SETTINGS_OUT/sdcard" AETHER_SCAN_FEED=/nonexistent-settings-test \
    SIM_TIMEOUT=240 run_sim "$SIM" --test-settings)
  settings_rc=$?
  echo "$settings_log" | grep -E '^  |^E harness:|^settings:'
  [ "$settings_rc" -eq 0 ] || fail=$((fail+1))
done
case "$SETTINGS_OUT" in /tmp/aether-ui-settings.*) rm -rf -- "$SETTINGS_OUT";; esac

echo
echo "personal settings, local feedback and PIN validation:"
python3 "$ROOT/test/host/run_settings_personal.py" || fail=$((fail+1))
python3 "$ROOT/test/host/run_settings_details.py" || fail=$((fail+1))

echo
echo "control-center composition, hardware availability and persistence:"
python3 "$ROOT/test/host/run_control.py" || fail=$((fail+1))

echo
echo "compact home, both panels, full names and pointer interactions:"
home_log=$(python3 "$ROOT/test/host/run_launcher.py")
home_rc=$?
echo "$home_log" | grep -E '^  |^E harness:|^launcher:|^E launcher:|^E overlay:'
[ "$home_rc" -eq 0 ] || fail=$((fail+1))

echo
echo "a Bluetooth device read, and one of its values live:"
python3 "$ROOT/test/ui/ble_session.py" || fail=$((fail+1))
python3 "$ROOT/test/ui/ble_live.py" || fail=$((fail+1))

echo
echo "a calendar reminder a day ahead, and where it opens:"
CALENDAR_OUT=$(mktemp -d /tmp/aether-ui-calendar.XXXXXX)
mkdir -p "$CALENDAR_OUT/sdcard" "$CALENDAR_OUT/store"
cp "$ROOT/test/ui/maps-nvs.txt" "$CALENDAR_OUT/sim_nvs.txt"
calendar_log=$(cd "$CALENDAR_OUT" && AETHER_SIM_SD="$CALENDAR_OUT/sdcard" AETHER_SIM_STORE="$CALENDAR_OUT/store" \
  run_sim "$SIM" --test-calendar)
calendar_rc=$?
echo "$calendar_log" | grep -E '^  |^E harness:|^calendar:'
[ "$calendar_rc" -eq 0 ] || fail=$((fail+1))
case "$CALENDAR_OUT" in /tmp/aether-ui-calendar.*) rm -rf -- "$CALENDAR_OUT";; esac

echo "clocks, touch targets, label input and live rotation:"
CLOCK_OUT=$(mktemp -d /tmp/aether-ui-clocks.XXXXXX)
for clock_panel in tft amoled; do
  mkdir -p "$CLOCK_OUT/$clock_panel/sdcard" "$CLOCK_OUT/$clock_panel/store"
  cp "$ROOT/test/ui/maps-nvs.txt" "$CLOCK_OUT/$clock_panel/sim_nvs.txt"
  clock_log=$(cd "$CLOCK_OUT/$clock_panel" && AETHER_PANEL="$clock_panel" \
    AETHER_SIM_SD="$CLOCK_OUT/$clock_panel/sdcard" \
    AETHER_SIM_STORE="$CLOCK_OUT/$clock_panel/store" AETHER_SCAN_FEED=/nonexistent-clocks-test \
    SIM_TIMEOUT=240 run_sim "$SIM" --test-clocks)
  clock_rc=$?
  echo "$clock_log" | grep -E '^  |^E harness:|^clocks:|^E (touch|clip|offscreen|audit):'
  [ "$clock_rc" -eq 0 ] || fail=$((fail+1))
done
case "$CLOCK_OUT" in /tmp/aether-ui-clocks.*) rm -rf -- "$CLOCK_OUT";; esac

echo
echo "maps, 2048 nodes and cross-app return:"
MAP_OUT=$(mktemp -d /tmp/aether-ui-maps.XXXXXX)
mkdir -p "$MAP_OUT/sim/store" "$MAP_OUT/sdcard/Meshtastic"
cp "$ROOT/test/ui/maps-nvs.txt" "$MAP_OUT/sim_nvs.txt"
if [ -d "$ROOT/sim/sdcard/maps" ]; then
  cp -R "$ROOT/sim/sdcard/maps" "$MAP_OUT/sdcard/"
fi
maps_log=$(cd "$MAP_OUT" && AETHER_SIM_SD="$MAP_OUT/sdcard" \
  AETHER_SCAN_FEED=/nonexistent-maps-test SIM_TIMEOUT=240 run_sim "$SIM" --test-maps)
maps_rc=$?
echo "$maps_log" | grep -E '^  |^E harness:|^maps:'
[ "$maps_rc" -eq 0 ] || fail=$((fail+1))
case "$MAP_OUT" in /tmp/aether-ui-maps.*) rm -rf -- "$MAP_OUT";; esac

echo
echo "Meshtastic node retention, legacy migration and empty chats:"
python3 "$ROOT/test/host/run_mesh_retention.py" --binary "$SIM" --retention-only || fail=$((fail+1))

echo
echo "Meshtastic GPS requests on both panels:"
python3 "$ROOT/test/host/run_mesh_gnss.py" --binary "$SIM" || fail=$((fail+1))

echo
echo "Meshtastic identity drafts and app-owned configuration on both panels:"
python3 "$ROOT/test/host/run_mesh_config.py" || fail=$((fail+1))
python3 "$ROOT/test/host/run_mesh_security_ui.py" --binary "$SIM" || fail=$((fail+1))

echo
echo "Sub-GHz workbench, both panels and orientations:"
for sg_panel in amoled tft; do
  SG_OUT=$(mktemp -d /tmp/aether-ui-subghz.XXXXXX)
  mkdir -p "$SG_OUT/sdcard" "$SG_OUT/store"
  printf 'setup\tdone\ti\t1\ni18n\tlang\ti\t0\n' > "$SG_OUT/sim_nvs.txt"
  sg_log=$(cd "$SG_OUT" && AETHER_PANEL="$sg_panel" AETHER_SIM_SD="$SG_OUT/sdcard" \
    run_sim "$SIM" --test-subghz)
  sg_rc=$?
  echo "$sg_log" | grep -E '^  |^E harness:|^subghz UI:'
  [ "$sg_rc" -eq 0 ] || fail=$((fail+1))
  case "$SG_OUT" in /tmp/aether-ui-subghz.*) rm -rf -- "$SG_OUT";; esac
done

echo
echo "First-boot setup, navigation, rotation and interruption recovery:"
python3 "$ROOT/test/host/run_setup.py" --shots "$OUT/setup" || fail=$((fail+1))

# The story is one run, one device, the sequence a person performs. Every
# scenario above is a slice; this is the only check that fails when the SEAMS
# between them are wrong.
echo
echo "story:"
# From the same fixed state as the scenarios: in sim/ it inherited the
# developer's settings, and with airplane mode left on there no aircraft is
# ever heard and every step after the first fails. One run, its status kept.
STORY_OUT=$(mktemp -d /tmp/aether-ui-story.XXXXXX)
mkdir -p "$STORY_OUT/store"
cp "$ROOT/test/ui/scenarios-nvs.txt" "$STORY_OUT/sim_nvs.txt"
story_log=$(cd "$STORY_OUT" && AETHER_SIM_SD="$ROOT/sim/sdcard" AETHER_SIM_STORE="$STORY_OUT/store" \
  AETHER_SCAN_FEED="$ROOT/test/ui/feeds/story.txt" run_sim "$SIM" --story)
story_rc=$?
echo "$story_log" | grep -E "^  |^story:"
[ "$story_rc" -eq 0 ] || fail=$((fail+1))
case "$STORY_OUT" in /tmp/aether-ui-story.*) rm -rf -- "$STORY_OUT";; esac

echo
echo "ui: $pass ok, $fail failed, $new recorded"
[ $fail -eq 0 ]
