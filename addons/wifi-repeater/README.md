# wifi-repeater

**What it improves:** the camera repeats its Wi-Fi as a second network, on the same home network: clients get
normal home addresses from the router, and `.local` names (like `homeassistant.local`) work. I use it to bring
Wi-Fi to a spot the router does not reach but the camera does.

It is the same add-on as on my XM cameras: its README in the [icsee-ptz](https://github.com/dbuezas/icsee-ptz)
repo (`fw-addons/shared/wifi-repeater`) explains how it works, the memory guard and chains. The script and the
three C helpers here are copies of the ones there; the other files are what the CareCam needs:

| File | What it is |
|---|---|
| `repeaterd.sh` | the repeater: one reconcile loop every 5 s (copy) |
| `mdnsrelay.c`, `dhcpfwd.c`, `wifictl.c` | `.local` relay, DHCP relay, Wi-Fi queries (copies) |
| [`../shared/minilibc.c`](../shared/minilibc.c) | the few C library functions those helpers use, made from system calls: the CareCam's ARMv6 CPU crashes in every usual C library before `main()` ([`../../webapp/bridge/carecam_ws.c`](../../webapp/bridge/carecam_ws.c) explains why) |
| `build.sh` | builds `out/mdnsrelay`, `out/dhcpfwd` and `out/wifictl` (5 to 10 KB each) |
| `boot.sh` | the boot step: runs `repeaterd` with this camera's paths (access point on `wlan1`, the radio's spare interface; hostapd from `/app/bin`) |

## Use

```sh
python3 addons/install.py CAMERA_IP install wifi-repeater
python3 addons/install.py CAMERA_IP repeater MY-REPEATER     # asks for its WPA2 password, then turns it on
python3 addons/install.py CAMERA_IP repeater off             # or on
python3 addons/install.py CAMERA_IP remove wifi-repeater     # also deletes the config (and its password)
```

The config is `/app/userdata/repeater.conf` (`ssid=`, `pass=`, `enabled=`; the other keys are in the icsee-ptz
README). `repeaterd` reads it every 5 s, so a change needs no restart. Log: `/var/run/repeater/log`.

With [`web-page-on-port-80`](../web-page-on-port-80/), Home Assistant shows a switch and the network's name and
password (the bridge serves the config: `GET /addon/wifi-repeater`, and `PUT` with some `key=value` lines to change
them; no login, like the rest of this camera). The integration looks for the add-on when it loads: reload it after
installing the add-on.

## Tested

2026-12-12: an X2C-WR camera as the client got its address through the CareCam, and was reachable from the
home network at about 10 Mbit/s. The access point runs alongside the camera's own Wi-Fi link (`wlan0`) on
the same channel, with about 5 MB of memory left free. The CareCam was also a client at the end of a chain of two
repeaters.
