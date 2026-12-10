#!/bin/sh
# Build the page (dist/index.html) and the bridge (dist/carecam_ws) for the CareCam's ARMv6 CPU.
# Needs bun and an ARM cross gcc (Homebrew's arm-linux-musleabihf-gcc; only its compiler and libgcc are used:
# the bridge is freestanding, see the top of bridge/carecam_ws.c).
set -e
here=$(cd "$(dirname "$0")" && pwd)
cd "$here"
[ -d node_modules ] || bun install
# tsc --noEmit, then vite; quiet unless it fails (a type error stops the build here, with its messages)
out=$(bun run build 2>&1) || { printf '%s\n' "$out"; exit 1; }
CC=${CC:-arm-linux-musleabihf-gcc}
# armv6 + plain VFP: no NEON, no DMB (the FH8626V100 has neither)
$CC -march=armv6 -marm -mfpu=vfp -mfloat-abi=hard -Os -Wall -Wextra -ffreestanding -fno-builtin -nostdlib -nostartfiles \
  -static -ffunction-sections -fdata-sections -Wl,--gc-sections -Wl,--build-id=none \
  -o dist/carecam_ws bridge/start.s bridge/carecam_ws.c -lgcc
${CC%gcc}strip dist/carecam_ws
ls -l dist/index.html dist/carecam_ws
