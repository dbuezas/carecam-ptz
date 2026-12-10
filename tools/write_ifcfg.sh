#!/bin/sh
# write_ifcfg.sh — write a CareCam/Hemeng SD-card Wi-Fi config onto a mounted microSD.
#
# The camera firmware (app_config.sh, runs every boot) copies
#   /mnt/sd/.appcfg/<MODEL>/ifcfg.wlan0  ->  /app/userdata/ifcfg.wlan0
# and net_cfg turns that into wpa_supplicant.conf when STA mode starts. net_cfg also
# references /mnt/sd/wifi/ifcfg.wlan0 directly. It writes BOTH locations to maximize the
# chance of a hit (one needs the model name, the other may not). See firmware/PROVISIONING.md.
#
# Usage:
#   ./write_ifcfg.sh <sd_mount_point> <SSID> <PASSWORD> [MODEL]
# Example:
#   ./write_ifcfg.sh /Volumes/CAM_SD "MyWiFi" "MyPass" AJL33PQ0866
#   ./write_ifcfg.sh /Volumes/CAM_SD "MyWiFi" "MyPass"            # model unknown -> only /wifi/ path
#
# For OPEN networks: pass an empty password "" (edit KEY_MGMT to NONE below if needed).

set -e
MP="$1"; SSID="$2"; PSK="$3"; MODEL="$4"

if [ -z "$MP" ] || [ -z "$SSID" ]; then
    echo "usage: $0 <sd_mount_point> <SSID> <PASSWORD> [MODEL]" >&2
    exit 2
fi
[ -d "$MP" ] || { echo "mount point $MP not found" >&2; exit 1; }

if [ -n "$PSK" ]; then
    KEYMGMT="WPA-PSK"; SEC="WPA2-PSK"
    PSK_LINE="WIFI_PSK=$PSK"
else
    KEYMGMT="NONE"; SEC=""
    PSK_LINE="# open network, no WIFI_PSK"
fi

make_cfg() {
    cat > "$1" <<EOF
WIFI_SSID=$SSID
$PSK_LINE
WIFI_KEY_MGMT=$KEYMGMT
WIFI_SECURITY=$SEC
DHCP=yes
EOF
}

# Path A: /mnt/sd/wifi/ifcfg.wlan0 (no model needed; net_cfg references it directly)
mkdir -p "$MP/wifi"
make_cfg "$MP/wifi/ifcfg.wlan0"
echo "wrote $MP/wifi/ifcfg.wlan0"

# Path B: /mnt/sd/.appcfg/<MODEL>/ifcfg.wlan0 (+ opt=anyway to force overwrite each boot)
if [ -n "$MODEL" ]; then
    mkdir -p "$MP/.appcfg/$MODEL"
    make_cfg "$MP/.appcfg/$MODEL/ifcfg.wlan0"
    printf 'anyway\n' > "$MP/.appcfg/$MODEL/opt"
    echo "wrote $MP/.appcfg/$MODEL/ifcfg.wlan0 (+ opt=anyway)"
else
    echo "MODEL not given -> skipped /.appcfg/<model>/ path (get it from 'myinfo.sh img_model' or the label)"
fi

sync
echo "Done. Eject the SD, insert into a powered-off camera, power on."
