#!/usr/bin/env bash
# run_cups.sh [parallel runs] [frames]
# Plays cups from the first race to the main menu on ctr360-le: two-player arcade
# cups on every CTR Unlimited track and arena and every retail track, then Versus
# cups for 2-4, driven through the pad path (CTR_TEST_DRIVE), some with a warp orb
# always in play (CTR_TEST_ORB). A fault, a hang or a cup that stops short fails.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
export OUT="${BEHOST_BUILD:-$ROOT/build-behost}" RUNS="${BEHOST_RUNS:-/root/behost-runs}/cups" INI="$ROOT/tools/behost/ctr360.ini"
export U="$ROOT/../CTR-unlimited/CTR-unlimited.bin" R="$ROOT/../CTR - Crash Team Racing (USA)/CTR - Crash Team Racing (USA).bin"
export FRAMES="${2:-24000}"
cup() {
  local img="$U" d="$RUNS/$1-$2-${3:-}" cup=$2 got players=2 mode=400000
  [[ "${3:-}" == versus* ]] && players=${3#versus} mode=0
  [ "$1" = retail ] && img="$R"
  rm -rf "$d"; mkdir -p "$d/assets" "$d/memcards"; ln -s "$img" "$d/assets/ctr-u.bin"; cp "$INI" "$d/ctr360.ini"
  ( cd "$d" && env $([ "${3:-}" = orb ] && echo CTR_TEST_ORB=1) CTR_TEST_CUP="$cup" CTR_TEST_LEVEL="${cup%%,*}" CTR_TEST_MODE1=$mode CTR_TEST_PLAYERS=$players \
      CTR_TEST_LAPS=1 CTR_TEST_DRIVE=1 BEHOST_ROOT="$d" BEHOST_TRACE="$d/trace.txt" BEHOST_LOG="$d/game.log" \
      BEHOST_FRAMES="$FRAMES" timeout -s ABRT 170 "$OUT/ctr360-le" > "$d/stdout.txt" 2>&1 )
  local e=$?
  got=$(grep -a -o 'request from=[0-9]* to=[0-9]*' "$d/game.log" | sed 's/.*to=//' | tr '\n' ' ')
  # the four tracks in order, the podium (25), then the menu (39)
  if [ $e = 0 ] && [[ "$got" == *"${cup//,/ } 25 39 "* ]]; then echo "ok   $1 $cup ${3:-}"; else
    echo "FAIL $1 $cup ${3:-} exit=$e tracks: $got $(grep -a '\[fault\]' "$d/game.log" | head -2 | tr '\n' ' ')"; fi
}
export -f cup
{ for c in 0,1,2,3 4,5,6,7 8,9,10,11 12,13,14,15 16,17,18,19 20,21,22,23 24,23,22,5; do echo "ctru $c"; echo "ctru $c orb"; done
  for c in 0,1,2,3 4,5,6,7 8,9,10,11 12,13,14,15 16,17,5,10; do echo "retail $c"; echo "retail $c orb"; done
  for n in 2 3 4; do echo "ctru 3,20,14,23 versus$n"; echo "retail 6,14,4,8 versus$n"; done
} | xargs -P "${1:-3}" -L1 bash -c 'cup "$@"' _ | tee "$RUNS.txt"
! grep -q FAIL "$RUNS.txt"
