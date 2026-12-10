#!/bin/sh
# start-mods-at-boot kit. Two steps, each one prepares the SD card (FAT, mounted on this computer):
#   ./kit.sh backup /Volumes/CARD   card that backs up every flash partition of the camera to backup/
#   ./kit.sh flash  /Volumes/CARD   from that backup: the new app partition, with the backup for recovery
# Put the card in the camera and reboot it after each step. See README.md.
# Needs: arm-linux-musleabihf-gcc (Homebrew), squashfs-tools (unsquashfs, mksquashfs).
set -e
cd "$(dirname "$0")"
STEP=$1 CARD=$2
[ -n "$STEP" ] && [ -d "$CARD" ] || { sed -n '2,6p' "$0"; exit 2; }
U="$CARD/upgrade"
mkdir -p "$U" out

# the flasher and the boot script (both steps put them on the card)
arm-linux-musleabihf-gcc -march=armv6 -marm -mfpu=vfp -mfloat-abi=hard -Os -Wall -Wextra \
	-ffreestanding -fno-builtin -nostdlib -nostartfiles -static -ffunction-sections -fdata-sections \
	-Wl,--gc-sections -Wl,--build-id=none -o out/mtdflash ../../webapp/bridge/start.s mtdflash.c -lgcc
arm-linux-musleabihf-strip out/mtdflash
cp out/mtdflash iu.sh "$U/"

case $STEP in
backup)
	rm -f "$U/DO_INSTALL" "$U/app_new.sqsh" "$U/app_orig.sqsh"
	touch "$U/DO_DUMP"
	echo "Card ready: put it in the camera, reboot it, wait 1 minute, then run: $0 flash $CARD"
	;;
flash)
	DUMP="$CARD/backup/mtd6.bin"
	[ -f "$DUMP" ] || { echo "no $DUMP: run '$0 backup' first, and boot the camera with that card" >&2; exit 1; }
	[ "$(stat -f%z "$DUMP")" = 3866624 ] || { echo "$DUMP is not 3866624 bytes: not the app partition this kit knows" >&2; exit 1; }
	W=out/appfs
	rm -rf "$W" # intentional: rebuild the extracted tree from scratch every time
	unsquashfs -q -d "$W" "$DUMP" >/dev/null || { echo "$DUMP is not a squashfs image" >&2; exit 1; }
	grep -q "app_post.sh" "$W/start.sh" 2>/dev/null || { echo "this firmware's start.sh does not run app_post.sh: refusing" >&2; exit 1; }
	[ ! -e "$W/abin/app_post.sh" ] || cmp -s "$W/abin/app_post.sh" app_post.sh || { echo "the firmware already has another app_post.sh: refusing" >&2; exit 1; }
	chmod -R u+w "$W" # macOS extraction drops some write bits
	cp app_post.sh "$W/abin/app_post.sh"
	chmod 755 "$W/abin/app_post.sh"
	mksquashfs "$W" "$U/app_new.sqsh" -comp xz -b 131072 -force-uid 1000 -force-gid 1000 -noappend -no-xattrs -no-progress >/dev/null
	[ "$(stat -f%z "$U/app_new.sqsh")" -le 3866624 ] || { echo "app_new.sqsh too big" >&2; exit 1; }
	cp "$DUMP" "$U/app_orig.sqsh"
	rm -f "$U/DO_DUMP"
	touch "$U/DO_INSTALL"
	if [ "$(md5 -q "$DUMP")" = "$(md5 -q ../../firmware/original/mtd6_app.bin 2>/dev/null)" ]; then
		echo "Your app partition is the same as the one I tested on."
	else
		echo "Your app partition differs from the one I tested on (other firmware version). The hook was checked; it should work, but it is untested."
	fi
	echo "Card ready: put it in the camera and reboot it. After about 2 minutes, check install.log on the card, then take the card out."
	;;
*) sed -n '2,6p' "$0"; exit 2 ;;
esac
