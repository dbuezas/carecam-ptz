#!/bin/sh
# Builds out/localonlyd for the CareCam: musl's headers, no C library (../shared/minilibc.c and
# ../../webapp/bridge/start.s instead: minilibc.c says why), ARMv6 flags as for webapp/bridge/carecam_ws.
set -e
cd "$(dirname "$0")"
mkdir -p out
arm-linux-musleabihf-gcc -march=armv6 -marm -mfpu=vfp -mfloat-abi=hard -Os -Wall -fno-builtin -fno-stack-protector \
	-nostdlib -nostartfiles -static -ffunction-sections -fdata-sections -Wl,--gc-sections -Wl,--build-id=none \
	-o out/localonlyd ../../webapp/bridge/start.s ../shared/minilibc.c localonlyd.c -lgcc
arm-linux-musleabihf-strip out/localonlyd
ls -l out
