# start-mods-at-boot

**What it improves:** the camera starts the other add-ons by itself at every boot. Without it they
work until the next reboot only.

The camera's start scripts are in the read-only app partition (`mtd6`, squashfs), and none of them runs
anything from writable flash. This kit changes that partition once, from the SD card, with a way back.
The only change: a new file, `/app/abin/app_post.sh`. The stock `start.sh` already runs it after `apollo`
if it exists. It runs `/app/userdata/boot.sh`, which is writable, so every later change goes over the
network, with no second flash.

## Safety

- The new partition is built from **your camera's own** partition, read from the camera in step 1.
  Never from mine: another firmware version would break.
- `kit.sh flash` refuses unless that backup is exactly the app partition size, is a squashfs image, has a
  `start.sh` that runs `app_post.sh`, and has no other `app_post.sh` yet.
- `mtdflash` only ever opens `/dev/mtd6`, refuses any other partition geometry, and reads everything back
  after writing. On an error `iu.sh` writes your original back.
- It runs at boot before `apollo`, which holds the watchdog: in that window nothing reboots the camera.
  I tested a 150 s pause there.
- If the new partition does not mount, the next boot (card still in) writes your original back.

## Steps

You need an SD card (FAT), and on this computer `arm-linux-musleabihf-gcc` (Homebrew) and
`squashfs-tools`.

1. **Backup.** Mount the card on this computer and run:
   ```sh
   addons/start-mods-at-boot/kit.sh backup /Volumes/CARD
   ```
   Put the card in the camera and reboot it (unplug and plug). After a minute the card has
   `backup/mtd0.bin` … `mtd6.bin` (all of the camera's flash, read only) and `install.log`.
   **Keep that backup somewhere safe.** It is the only way back to stock.
2. **Flash.** Card back in this computer:
   ```sh
   addons/start-mods-at-boot/kit.sh flash /Volumes/CARD
   ```
   It builds `upgrade/app_new.sqsh` (your partition plus `app_post.sh`) and keeps your partition as
   `upgrade/app_orig.sqsh`. Card in the camera, reboot. After about 2 minutes the camera runs the new
   partition. Check `install.log`, then **take the card out**: while it is in, the recovery is armed.
3. Install the add-ons you want: see [`../README.md`](../README.md).

**Back to stock:** copy `upgrade/app_orig.sqsh` over `upgrade/app_new.sqsh` on the card, create an empty
`upgrade/DO_INSTALL`, put the card in and reboot.

A factory reset does not undo the flash (it only deletes `/app/userdata`): install the add-ons again with
`../install.py`, no second flash.

## Files

| File | What it does |
|---|---|
| `kit.sh` | prepares the card: `backup` (step 1) and `flash` (step 2) |
| `iu.sh` | the SD boot hook (the stock `app_init.sh` runs `/mnt/sd/upgrade/iu.sh` as root): backup, install, recovery. Log: `install.log` |
| `mtdflash.c` | the flasher: freestanding ARMv6 (no libc, like `carecam_ws`) |
| `app_post.sh` | the file added to `/app/abin/` |
| `boot.sh` | `/app/userdata/boot.sh` (copied by `../install.py`): runs every `/app/userdata/boot.d/*.sh` |

## Tested

On my unit, 2026-12-11: flashed twice, each write read back and matched. An early version of the hook ran
`/app/userdata/web.sh` instead of `boot.sh`; on such a camera `../install.py` makes `web.sh` a one-line
`exec /app/userdata/boot.sh`, so no second flash is needed.
