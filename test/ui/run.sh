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
# Run from sim/: the simulator resolves /sdcard, /store and its NVS relative to
# its own directory, so anywhere else it comes up with no card and no settings.
SIM="$ROOT/sim/build/aether_sim"
GOLD="$ROOT/test/ui/golden"
OUT=$(mktemp -d)
[ -x "$SIM" ] || { echo "build the simulator first: cd sim && ./run.sh --smoke"; exit 1; }

pass=0 fail=0 new=0
while IFS='|' read -r name feed app flags expect; do
  name=$(echo "$name" | xargs); [ -z "$name" ] && continue
  case "$name" in \#*) continue;; esac
  feed=$(echo "$feed" | xargs); app=$(echo "$app" | xargs)
  flags=$(echo "$flags" | xargs); expect=$(echo "$expect" | xargs)

  if [ "$feed" = "-" ]; then unset AETHER_SCAN_FEED
  else export AETHER_SCAN_FEED="$ROOT/test/ui/feeds/$feed.txt"; fi

  ref="$GOLD/$name.bmp"; shot="$OUT/$name.bmp"
  cmp_arg=""; [ -f "$ref" ] && [ $UPDATE -eq 0 ] && cmp_arg="--compare $ref"
  # shellcheck disable=SC2086
  got=$(cd "$ROOT/sim" && "$SIM" --shot "$app" "$shot" $flags $cmp_arg 2>&1)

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

# The story is one run, one device, the sequence a person performs. Every
# scenario above is a slice; this is the only check that fails when the SEAMS
# between them are wrong.
echo
echo "story:"
if (cd "$ROOT/sim" && AETHER_SCAN_FEED="$ROOT/test/ui/feeds/story.txt" \
      ./build/aether_sim --story 2>&1) | grep -E "^  |^story:"; then
  (cd "$ROOT/sim" && AETHER_SCAN_FEED="$ROOT/test/ui/feeds/story.txt" \
     ./build/aether_sim --story >/dev/null 2>&1) || fail=$((fail+1))
fi

echo
echo "ui: $pass ok, $fail failed, $new recorded"
[ $fail -eq 0 ]
