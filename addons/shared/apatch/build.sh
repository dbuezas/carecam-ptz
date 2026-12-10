#!/bin/sh
# Builds out/apatch (freestanding ARMv6, same flags as webapp/bridge/carecam_ws).
set -e
cd "$(dirname "$0")"
mkdir -p out
arm-linux-musleabihf-gcc -march=armv6 -marm -mfpu=vfp -mfloat-abi=hard -Os -Wall -Wextra \
	-ffreestanding -fno-builtin -nostdlib -nostartfiles -static -ffunction-sections -fdata-sections \
	-Wl,--gc-sections -Wl,--build-id=none -o out/apatch ../../../webapp/bridge/start.s apatch.c -lgcc
arm-linux-musleabihf-strip out/apatch
ls -l out/apatch
