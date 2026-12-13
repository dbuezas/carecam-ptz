#!/bin/sh
# Builds out/lightsd for the CareCam: lightsd.c (from my XM camera repo, icsee-ptz, with this camera's paths), this
# camera's gpio.h, musl's headers and no C library (../shared/minilibc.c and ../../webapp/bridge/start.s instead:
# minilibc.c says why), ARMv6 flags as for webapp/bridge/carecam_ws.
set -e
cd "$(dirname "$0")"
mkdir -p out
arm-linux-musleabihf-gcc -march=armv6 -marm -mfpu=vfp -mfloat-abi=hard -Os -Wall -fno-builtin -fno-stack-protector \
	-nostdlib -nostartfiles -static -ffunction-sections -fdata-sections -Wl,--gc-sections -Wl,--build-id=none \
	-o out/lightsd ../../webapp/bridge/start.s ../shared/minilibc.c lightsd.c -lgcc
arm-linux-musleabihf-strip out/lightsd
ls -l out
