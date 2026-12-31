#!/usr/bin/env bash
# run_pair.sh <name> <ctru|retail> <frames> [pad script file] [dump first-last]
# Runs ctr360-le on the original disc and ctr360-be (qemu-ppc) on the console's
# converted image with the same pad script; traces in $RUNS/<name>/{le,be}.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="${BEHOST_BUILD:-$ROOT/build-behost}"
RUNS="${BEHOST_RUNS:-/root/behost-runs}"
name=$1 kind=$2 frames=$3 pad=${4:-} dump=${5:-}
case $kind in
  ctru) le_img="$ROOT/../CTR-unlimited/CTR-unlimited.bin"; be_img="$OUT/images/ctru-console.bin" ;;
  retail) le_img="$ROOT/../CTR - Crash Team Racing (USA)/CTR - Crash Team Racing (USA).bin"; be_img="$OUT/images/retail-console.bin" ;;
  *) echo "kind: ctru or retail" >&2; exit 2 ;;
esac
for side in le be; do
  d="$RUNS/$name/$side"
  rm -rf "$d"; mkdir -p "$d/assets" "$d/memcards"
  if [ $side = le ]; then ln -s "$le_img" "$d/assets/ctr-u.bin"; else ln -s "$be_img" "$d/assets/ctr-u.bin"; fi
  cp "${BEHOST_INI:-$ROOT/tools/behost/ctr360.ini}" "$d/ctr360.ini"
  [ -n "$pad" ] && cp "$pad" "$d/assets/ctr360_pad_script.txt"
done
run() {
  local side=$1 d="$RUNS/$name/$1"
  local cmd=("$OUT/ctr360-$side")
  [ $side = be ] && cmd=(qemu-ppc "$OUT/ctr360-be")
  local v
  # Optional switches reach the game only when set: systemd-run -E passes
  # unset ones as empty strings, and the test-level aid read an empty
  # CTR_TEST_LEVEL as level 0 with no players.
  for v in BEHOST_DUMPINST BEHOST_DUMPPART BEHOST_DUMPDRV BEHOST_DUMPST BEHOST_TOUR BEHOST_TOUR_START BEHOST_TOUR_PLAYERS \
           BEHOST_INI CTR_TEST_LEVEL CTR_TEST_MODE1 CTR_TEST_MODE2 CTR_TEST_PLAYERS CTR_TEST_WEAPON CTR_TEST_BOSS \
           CTR_TEST_DRIVE CTR_TEST_CUP CTR_TEST_LAPS CTR_TEST_ORB; do
    [ -z "${!v:-}" ] && unset $v
  done
  ( cd "$d" && env BEHOST_ROOT="$d" BEHOST_TRACE="$d/trace.txt" BEHOST_LOG="$d/game.log" BEHOST_FRAMES="$frames" \
      BEHOST_DUMP="$dump" BEHOST_DUMPFILE="$d/dump.txt" timeout 3h "${cmd[@]}" > "$d/stdout.txt" 2>&1; echo "exit=$?" >> "$d/stdout.txt" )
}
start=$(date +%s)
run le & run be & wait
echo "done in $(( $(date +%s) - start ))s"
for side in le be; do printf '%s: %s frames, %s\n' $side "$(wc -l < "$RUNS/$name/$side/trace.txt")" "$(tail -1 "$RUNS/$name/$side/stdout.txt")"; done
