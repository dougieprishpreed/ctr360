#!/usr/bin/env bash
# Puts ctr360's xsdk patches (tools/xsdk/patches/xsdk-*.patch, in name order) on an xsdk checkout of its own.
#
#   tools/xsdk/apply_patches.sh <xsdk checkout>           applies the ones it lacks
#   tools/xsdk/apply_patches.sh --check <xsdk checkout>   changes nothing; fails unless it has them all
#
# Two patches may change the same file, and one under another can't be reverse-checked alone. So the working tree is
# compared with HEAD plus the first k patches, built in a scratch index. A checkout with other changes, or a patch that
# no longer applies, stops here.
set -euo pipefail
check=0
if [ "${1:-}" = --check ]; then check=1; shift; fi
XSDK="${1:?usage: apply_patches.sh [--check] <xsdk checkout>}"
HERE="$(cd "$(dirname "$0")" && pwd)"
patches=("$HERE"/patches/xsdk-*.patch)
index="$(mktemp -u)"
trap 'rm -f "$index" "$index.lock"' EXIT
with_index() { GIT_INDEX_FILE="$index" git -C "$XSDK" "$@"; }
applied=-1
for ((k = ${#patches[@]}; k >= 0; k--)); do
  with_index read-tree HEAD
  fits=1
  for ((i = 0; i < k; i++)); do
    with_index apply --cached "${patches[i]}" 2>/dev/null || { fits=0; break; }
  done
  if [ "$fits" = 1 ] && with_index diff --quiet; then applied=$k; break; fi
done
revision="$(git -C "$XSDK" rev-parse --short HEAD)"
if [ "$applied" -lt 0 ]; then
  echo "xsdk $revision at $XSDK has changes other than ctr360's patches, or one no longer applies to it" >&2; exit 1
fi
if [ "$check" = 1 ]; then
  if [ "$applied" -lt "${#patches[@]}" ]; then
    echo "xsdk $revision at $XSDK lacks $(basename "${patches[applied]}"): run tools/xsdk/deps.sh" >&2; exit 1
  fi
  exit 0
fi
for ((i = applied; i < ${#patches[@]}; i++)); do
  git -C "$XSDK" apply "${patches[i]}" || { echo "$(basename "${patches[i]}") no longer applies to xsdk $revision" >&2; exit 1; }
  echo "applied $(basename "${patches[i]}")"
done
