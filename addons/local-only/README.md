# local-only

**What it improves:** one switch cuts the camera off from the internet. While it is on, the camera's own programs
cannot reach the internet at all: no cloud, no P2P relay, no phone-home, no firmware update check, no internet time.
Everything on the local network keeps working: Home Assistant, the web page, RTSP, ONVIF, and
[`wifi-repeater`](../wifi-repeater/) (its clients still reach the internet).

It is off by default. It is the same switch as on my XM cameras (the
[icsee-ptz](https://github.com/dbuezas/icsee-ptz) repo, `fw-addons/shared/local-only`), but it works another way
here (see "How it works").

## Use

```sh
python3 addons/install.py CAMERA_IP install local-only
```

With [`web-page-on-port-80`](../web-page-on-port-80/), the web page (Device tab) and Home Assistant show a
*Local-only mode* switch. Or write `/app/userdata/local-only.conf` over telnet: `enabled=0` is off, anything else
is on. It applies within 2 s, with no restart.

`/app/userdata/localonlyd status` says whether the filter is really on, and how many packets it has stopped.

A **factory reset turns it off**: the reset deletes `/app/userdata` (the switch, the program and its boot step), and
the camera is stock again after the reboot.

## Good to know

- **Time.** The camera cannot reach the internet time servers. Set its clock from Home Assistant (the
  *Sync clock* button), or let an automation press it once a day.
- **DNS questions still go to the router.** The camera still asks your router for its cloud names. No connection
  follows. Its built-in public DNS servers (114.114.114.114, 8.8.8.8 and others) are blocked.
- **Connections that were open before the switch** stop too: their next packet out is rejected.
- **Nothing from the internet gets an answer.** Replies to a public address are blocked like everything else, so
  the camera answers nothing that reaches it from the internet (a forwarded router port, for example). LAN hosts on a
  public IPv6 address still get answers: the camera's own IPv6 prefixes count as local.
- **The switch is only the wish.** `localonlyd` makes it real. If it is not running (removed by hand, crashed), the
  switch can show on while nothing is blocked. `localonlyd status` shows what the kernel really does.
- **At boot** it starts right after the camera's main program, a few seconds before the Wi-Fi connects.

## How it works

The camera's kernel has the packet filter built in (netfilter: `ip_tables`, `ip6_tables`, `REJECT`), but the
firmware has no `iptables` program. `localonlyd` writes the filter tables itself, with the same system calls as
iptables. When the switch is on, the `OUTPUT` chain is (as `iptables -S` would show it):

```
-A OUTPUT -o lo -j ACCEPT
-A OUTPUT -d 0.0.0.0/8 -j ACCEPT          (and 10/8, 127/8, 169.254/16, 172.16/12, 192.168/16, 224/4, 255.255.255.255)
-A OUTPUT -p tcp -j REJECT --reject-with tcp-reset
-A OUTPUT -j REJECT --reject-with icmp-admin-prohibited
```

The IPv6 table is the same, with `::1`, `fe80::/10`, `fc00::/7`, `ff00::/8` and the camera's own global prefixes
(from `/proc/net/if_inet6`, read again every 2 s, so a new prefix from the router is picked up). The camera has a
public IPv6 address on many home networks, so IPv6 needs the filter too.

- `OUTPUT` sees only the packets the camera itself sends. Packets it forwards for the repeater's clients go through
  `FORWARD`, which stays open.
- A blocked connection fails at once (TCP: "connection refused"; other packets: "operation not permitted"), so no
  program waits for a timeout.
- The config file is the only source of truth. `localonlyd` reads it as Home Assistant and the web page do:
  `key=value` lines, the last `enabled` line wins, and the switch is on unless that value is exactly `0` (a missing
  key or file also means on; the boot step writes `enabled=0` when the file is missing, so the default is off).
  Every 2 s it compares the kernel's tables with the ones the file asks for, and replaces a table that differs.
  When it stops (`killall localonlyd`), it puts the stock tables back: no rules, everything allowed. It only ever
  writes the stock table or the local-only one, so a crash can never block the local network; a reboot clears both.
- Another way, as on the XM cameras, would be a library that every program loads (`LD_PRELOAD`). It does not fit
  here: the main program starts before any add-on can set that up, and the C library's own DNS lookups would pass
  around it.

## Files

| File | What it is |
|---|---|
| `localonlyd.c` | the program (no C library, like the other add-ons: [`../shared/minilibc.c`](../shared/minilibc.c)) |
| `build.sh` | builds `out/localonlyd` (about 8 KB) |
| `boot.sh` | the boot step: writes `enabled=0` if the config file is missing, then runs `localonlyd` |

## Tested

On my camera, 2026-12-13: first from RAM with a 5-minute limit, then installed. The kernel took the tables, and the
filter rejected the camera's own internet packets (14 IPv4 and 4 IPv6 in 5 minutes); `wget http://1.1.1.1` was refused
and `ping 8.8.8.8` failed at once. The LAN, RTSP, the command channel, ONVIF and the web page kept working, and the main
program's CPU use did not change. The Home Assistant switch turned it on and off within 2 s. Not tested yet: a reboot
with it on (the boot path).

Before that, in a virtual machine with a 32-bit ARM Linux kernel (QEMU). `iptables-legacy -S` there read back the rules
above, with the own IPv6 prefix; a new prefix appeared within 2 s. Local addresses worked; TCP, UDP and ping to the
internet failed at once, in IPv4 and IPv6. The switch turned on and off within 2 s. A rule added by hand was replaced.
The tables were stock again after `killall` and after a time limit (`localonlyd CONF SECONDS`, for a first test). After
`kill -9` the rules stayed as they were, and the local network still worked.
