#!/bin/sh
# start-mods-at-boot: SD-card backup, installer and self-recovery.
# Runs as root at early boot from the SD, BEFORE apollo starts (so the watchdog is not running yet:
# tested, the camera survives >150 s in this window).
#   upgrade/DO_DUMP     copy every flash partition to backup/ on the card (read only), then boot on
#   upgrade/DO_INSTALL  flash the app partition (/dev/mtd6) with app_new.sqsh: the camera's OWN partition,
#                       backed up with DO_DUMP, plus /app/abin/app_post.sh (which runs /app/userdata/boot.sh)
#
# Safety:
#   - mtdflash only ever touches /dev/mtd6 and refuses unless the partition geometry matches exactly.
#   - mtdflash reads the whole partition back and compares; a bad flash returns non-zero.
#   - The install trigger (DO_INSTALL) is consumed BEFORE flashing, so a failed boot never re-flashes the
#     bad image; instead the recovery branch restores the original.
#   - If the new partition does not even mount, /app/abin is missing on the next boot and the recovery
#     branch restores the original (also in the watchdog-free window).
U=/mnt/sd/upgrade
LOG=/mnt/sd/install.log
echo "--- iu.sh uptime=$(cat /proc/uptime)" >> $LOG

# Recovery: the app partition did not mount -> restore the original, then reboot.
if [ ! -d /app/abin ] ; then
    echo "app MISSING -> restore original" >> $LOG
    if [ -x $U/mtdflash ] && [ -f $U/app_orig.sqsh ] ; then
        $U/mtdflash $U/app_orig.sqsh >> $LOG 2>&1
        echo "restore rc=$? -> reboot" >> $LOG
        rm -f $U/DO_INSTALL
        sync
        reboot -f
    fi
    exit 0
fi

# Backup: only when triggered, and only once. Nothing is written to the camera's flash.
if [ -f $U/DO_DUMP ] ; then
    rm -f $U/DO_DUMP ; sync
    mkdir -p /mnt/sd/backup
    for n in 0 1 2 3 4 5 6 ; do
        cat /dev/mtdblock$n > /mnt/sd/backup/mtd$n.bin
        echo "dump mtd$n rc=$? $(md5sum /mnt/sd/backup/mtd$n.bin)" >> $LOG
    done
    cat /proc/mtd > /mnt/sd/backup/proc_mtd.txt
    sync
    echo "dump done" >> $LOG
fi

# Install: only when explicitly triggered, and only once.
if [ -f $U/DO_INSTALL ] ; then
    rm -f $U/DO_INSTALL ; sync          # consume the trigger first
    echo "installing new app partition" >> $LOG
    sync
    umount -l /app/userdata 2>/dev/null
    umount -l /app/res 2>/dev/null
    umount -l /app 2>/dev/null
    $U/mtdflash $U/app_new.sqsh >> $LOG 2>&1
    rc=$?
    echo "install mtdflash rc=$rc" >> $LOG
    if [ "$rc" != "0" ] ; then
        echo "install FAILED -> restore original" >> $LOG
        $U/mtdflash $U/app_orig.sqsh >> $LOG 2>&1
        echo "restore rc=$?" >> $LOG
    fi
    sync
    reboot -f
fi
exit 0
