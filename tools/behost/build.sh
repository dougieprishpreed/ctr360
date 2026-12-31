#!/usr/bin/env bash
# Build the byte-order test host twice from the console's prepared sources:
# ctr360-be (32-bit PowerPC, big-endian, run under qemu-ppc) and ctr360-le
# (32-bit x86). Same code, flags and back end; only the byte order differs.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="${BEHOST_BUILD:-$ROOT/build-behost}"
GEN="$OUT/gen"
B="$ROOT/tools/behost"
mkdir -p "$OUT"
python3 "$ROOT/tools/xsdk/prepare_sources.py" --root "$ROOT" --out "$GEN" >/dev/null
FLAGS=(-std=gnu17 -O1 -g -w -fno-strict-aliasing -fwrapv -funsigned-char -ffp-contract=off -fno-pic -no-pie
  -DCTR_NATIVE -D_XBOX -DCTR_XSDK -DCTR_BEHOST -include "$B/behost_compat.h"
  -I"$B/compat" -I"$B" -I"$GEN/platform/xbox360/sdl_shim" -I"$GEN/include" -I"$GEN")
# The console's MEMPACK address, from its "MEMPACK native backing" log line (platform/native_memory.c).
ARENA=-Wl,--section-start=.ctrarena=0x82a5f9d0
which="${1:-both}"
if [ "$which" != le ]; then
  powerpc-linux-gnu-gcc-14 "${FLAGS[@]}" -static "$ARENA" -o "$OUT/ctr360-be" "$B/main_behost.c" -lm
  echo "built $OUT/ctr360-be"
fi
if [ "$which" != be ]; then
  gcc -m32 -msse2 -mfpmath=sse -DCTR_GTE_BIG_ENDIAN=0 "${FLAGS[@]}" -static "$ARENA" -o "$OUT/ctr360-le" "$B/main_behost.c" -lm
  echo "built $OUT/ctr360-le"
fi
