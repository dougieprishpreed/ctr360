#!/usr/bin/env bash
# ctr360's own xsdk checkout for local console builds: a copy of the CTR360-XSDK distro's shared checkout
# (/opt/ctr360-xsdk/xsdk, which other projects build against, so it is never patched or rebuilt from here) at the
# same commit, with tools/xsdk/patches/xsdk-*.patch on top and its libraries built. Prints nothing else; then
#
#   XSDK=/opt/ctr360-xsdk/deps/xsdk ... tools/xsdk/build.sh
#
# Patches: xsdk-interlaced-output (from clover360: 1280x720 scaled onto 1080i and 480i outputs, which kept the
# kernel's 640x480 and so failed vulkan4xenon's swapchain; progressive outputs write the same registers as before) and
# xsdk-sd-interlaced-output (from balatro360, on top of it: 480i and 576i, where the first one stopped the display, have
# the kernel set the scaler, with the picture letterboxed by the output's window on a 4:3 screen; every scaled output
# resets the window. Not seen on a 480i screen yet). apply_patches.sh adds the ones the checkout lacks.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SHARED=/opt/ctr360-xsdk/xsdk
XSDK="${XSDK:-/opt/ctr360-xsdk/deps/xsdk}"
TOOLCHAIN="${TOOLCHAIN:-/opt/ctr360-xsdk/toolchain/bin/powerpc-xsdk-elf-}"
if [ "$(readlink -f "$XSDK")" = "$(readlink -f "$SHARED")" ]; then
  echo "deps.sh: $SHARED is the shared checkout; give XSDK a copy of ctr360's own" >&2; exit 1
fi
if [ ! -d "$XSDK/.git" ]; then
  mkdir -p "$(dirname "$XSDK")"
  if [ -d "$SHARED/.git" ]; then
    git clone -q "$SHARED" "$XSDK"
    git -C "$XSDK" checkout -q "$(git -C "$SHARED" rev-parse HEAD)"
    git -C "$XSDK" remote set-url origin https://github.com/xenosworks/xsdk.git
  else
    git clone -q https://github.com/xenosworks/xsdk.git "$XSDK"
  fi
fi
bash "$ROOT/tools/xsdk/apply_patches.sh" "$XSDK"
make -C "$XSDK" -s -j"${JOBS:-1}" TOOLCHAIN="$TOOLCHAIN" build/libxsdk.a build/host/libxsc.so
