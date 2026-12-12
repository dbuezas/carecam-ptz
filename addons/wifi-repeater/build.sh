#!/bin/sh
# Builds out/mdnsrelay, out/dhcpfwd and out/wifictl for the CareCam: musl's headers, no C library (../shared/minilibc.c and
# ../../webapp/bridge/start.s instead; it says why), ARMv6 flags as for webapp/bridge/carecam_ws.
set -e
cd "$(dirname "$0")"
mkdir -p out
for t in mdnsrelay dhcpfwd wifictl; do
	arm-linux-musleabihf-gcc -march=armv6 -marm -mfpu=vfp -mfloat-abi=hard -Os -Wall -fno-builtin -fno-stack-protector \
		-nostdlib -nostartfiles -static -ffunction-sections -fdata-sections -Wl,--gc-sections -Wl,--build-id=none \
		-o out/$t ../../webapp/bridge/start.s ../shared/minilibc.c $t.c -lgcc
	arm-linux-musleabihf-strip out/$t
done
ls -l out
