# Wi-Fi provisioning of the CareCam / Hemeng (ZJ) FH8626V100 camera — static analysis

Goal: let a user with a dead vendor app put the camera onto home Wi-Fi.
Sources: the decompiled vendor app (SDK package `com.chinatelecom.smarthome.viewer` — the
**Hemeng / 和目 / "ZJ" SDK**, repackaged as `com.huiyun.care.viewer`), its native core
`libbusiness.so` (= `libhm_sdk`), and the firmware (`apollo` / `net_cfg` binaries and the
`/app/*.sh` rootfs scripts from the dump in [`original/`](original/)).

> **Easiest: the in-browser QR generator** → <https://dbuezas.github.io/carecam-ptz/>
> It builds the QR entirely in your browser (no server, no network requests, nothing
> stored — enforced by a Content-Security-Policy). Source: [`docs/index.html`](../docs/index.html).
> The `tools/provision_qr.py` CLI does the same from a terminal.

## TL;DR — three provisioning methods exist; pick by what you can do

| Method | Transport | Payload | Replicable w/o app? | Needs |
|---|---|---|---|---|
| **1. QR scan** | camera films a QR on your screen (no network) | **plaintext** `n=SSID&p=PWD&f=33&c=US` | **YES — easy, scriptable** | camera in "to‑be‑configured"/QR state, a lens, a screen |
| **2. SD‑card config** | file on microSD read at boot | shell `KEY=VALUE` (`WIFI_SSID=…`) | **YES — if unit has microSD + physical access** | microSD slot, know model name (or use `/mnt/sd/wifi/` path) |
| **3. AP‑direct (what the app does in AP mode)** | camera's own open Wi‑Fi AP + proprietary **"Tras" P2P** (binary, UDP/TCP) | binary SDK command `Cmd_SetAndAddPeerApDevice` | **NO (not cleanly)** — needs the SDK `.so`; not a documented HTTP/JSON endpoint | — |

**Bottom line for the literal question ("laptop joined to the camera AP sends SSID+pwd"):**
the AP‑mode handshake is NOT a simple socket you can script — it rides the vendor's
proprietary P2P transport and is realistically only reproducible by driving `libbusiness.so`
itself. **But you do not need it:** methods 1 (QR) and 2 (SD card) reach the same end state
(camera joins home Wi‑Fi) and are both cleanly replicable. Recommend QR first.

---

## Method 3 (the actual AP‑mode flow) — why it is the hard path

AP mode itself (firmware side, `re/app/ap_mode.cfg` + `wifi_mode.sh`):
- Camera becomes an **open** AP (`auth=none`), SSID `Care-AP<serial#>`, gateway **192.168.66.1**,
  DHCP 192.168.66.100‑199. (`ap_mode.cfg`: `ssid_prefix=Care-AP`, `ssid_type=sn`, `ip=192.168.66.1`,
  `auth=none`, `key=Aa12345678` is only used if `auth=wpa`, which it is not here.)

What the app does over that AP (`jadx-out/.../api/impl/activor/ZJAPDirectActivatorImpl.java`):
1. `startDirect()` → a 5 s timer repeatedly calls
   `NativeUser.connectDeviceByAP(mGateIp)` with `mGateIp = CurrentWiFiInfo().getGateIp()` (192.168.66.1).
2. `getDeviceIdBySsid(gateIp)` → native; learns the device id by talking to the camera.
3. `getWiFiList()` → camera scans and returns nearby APs (`WiFiBean` list).
4. `startConfig(ssid, pwd)` →
   `NativeUser.addDeviceByDeviceAPEx(deviceId, groupId, ssid, pwd, bindCode, "", timezone, country)`.
   `bindCode = NativeUser.getUsrToken()` — the owner token (see §"Bind token").

All of `connectDeviceByAP`, `getDeviceIdBySsid`, `addDeviceByDeviceAPEx`, `getWiFiList` are
**JNI natives** (`jadx-out/.../business/impl/NativeUser.java` lines 23‑45, 95, 127). The transport is
the vendor "Tras" P2P stack in `libbusiness.so` — confirmed symbols:
`ZJ_ConnectDeviceByAP`, `Cmd_SetAndAddPeerApDevice`, `Cmd_SetPeerAPPassWd`,
`TrasP2PSlot_NewUdp/NewTcp/Send/Recv/TCPConnect`, `TrasOldLan_SendBroadcast`,
`TrasLocalLan_ListenUDP/ListenTCP/JoinMemberShip` (multicast). Device side (`re/unpacked/apollo`):
`MsgCt_RecvSetWifiMsg`, `zj_dev_on_setwifi`, `TrasLocalLan_ParseBroadMsg`,
`TrasLocalLan_BroadSetWifiSuccessMsg`, log `mode=0, ssid:%s, password:%s new config`.

Discovery uses custom multicast groups **224.66.68.55 / 224.66.55.68** (and SSDP 239.255.255.250)
— strings in `re/unpacked/apollo`. The LAN listen port is read from a runtime config struct
(`TrasBase` +0x178, +6), not a hard‑coded literal (disasm `TrasLocalLan_ListenUDP` @0x1b5d1c), so
it isn't a fixed well‑known number you can just hit. The camera's listener is **UDP** (plus a TCP
accept) — consistent with the user's TCP scan seeing only 8554: a plain TCP scan won't reveal the
UDP P2P listener.

**Encryption/auth (THE KEY RISK):** the payload is a *binary* SDK command (`Cmd_SetAndAddPeerApDevice`
→ device `MsgCt_RecvSetWifiMsg`), not JSON/text — no `"ssid"`/`"password"` JSON keys exist in either
binary. It is framed and (at minimum) obfuscated by the Tras layer. I found **no clean, documented
plaintext socket** for it. The AES/MD5 present in `apollo` is for firmware‑image decryption and TLS
(`_ut_fwimg_get_aes_key`, mbedtls) and in `libbusiness` for x265 picture‑hash / AWS SigV4 / audio AEC
— i.e. **not conclusively the provisioning crypto**, but the framing alone already makes hand‑rolling
impractical. **Conclusion: reproducing method 3 means reimplementing the Tras P2P handshake +
command serialization, or loading `libbusiness.so` and calling the JNI yourself. Not worth it when
QR/SD exist.** (confirmed: native‑only transport, binary command; inferred: exact wire bytes/crypto —
would need instrumentation of the live `.so`.)

---

## Method 1 — QR provisioning (RECOMMENDED; plaintext, scriptable)

**Confirmed in the app** (`jadx-out/.../api/impl/activor/ZJQRActivatorImpl.java`, `generateQRCode()`
lines 188‑204). The app encodes Wi‑Fi creds into a QR as a **plaintext query string**, the camera
films it with its lens and parses it. Exact formats (`String.format`, no encoding/obfuscation):

```
Wi-Fi only, no account bind   (isOnlySetWiFi == true):
    CN region   :  n=<SSID>&p=<PASSWORD>&f=31&c=<country>
    non-CN      :  n=<SSID>&p=<PASSWORD>&f=33&c=<country>

Wi-Fi + bind to account:
    CN region   :  n=<SSID>&p=<PASSWORD>&i=<bindCode>&f=30&c=<country>
    non-CN      :  n=<SSID>&p=<PASSWORD>&i=<bindCode>&f=32&c=<country>

(4G cam: g=<groupId>&t=<groupToken>&b=<bindCode>&f=34&c=<country> — not relevant here)
If scan-4G supported, app appends "&b=1".
```
Field map: `n`=SSID, `p`=password, `i`=owner bind token (OPTIONAL — only to claim the device to an
account; **omit it to just join Wi‑Fi**), `f`=format/region flag, `c`=country code (e.g. `US`).

**Confirmed on the device** (`re/unpacked/apollo`): `ZJ_ParseWifiQRCodeString`, `zj_qrcode_parse`,
`recv WifiQR string is: %s`, `scan_wifi_mgmt`, `invalid_qrcode`, state `INDICATOR_WIFI_TOBE_CONFIG`.
The firmware's camera pipeline scans frames for this QR when the camera is unconfigured.

To just get online, the minimal string is e.g. `n=MyWiFi&p=MyPass&f=33&c=US`.
Generate it with `tools/provision_qr.py` (below), show it fullscreen, hold the camera ~15‑25 cm from
the screen after a factory reset while the LED/voice says "to be configured". The camera parses it,
writes its STA config, and joins.

- Confirmed: QR string format (app) + parser presence (firmware).
- Needs live test: that THIS unit enters QR‑scan state on reset (some units default to AP mode;
  many support both). Watch for the "ready to configure"/"waiting to connect" voice prompt, which
  is when it scans. If it only does AP, use method 2 or drive the SDK.

---

## Method 2 — SD‑card config file (RECOMMENDED if the unit has a microSD slot)

**Confirmed in firmware** `re/app/app_config.sh` (runs every boot via `app_init.sh:89‑90`):
```
sd_app_cfg_dir=/mnt/sd/.appcfg/${model_name}     # model_name = `myinfo.sh img_model`
sd_app_cfg_wifi=${sd_app_cfg_dir}/ifcfg.wlan0
...
if [ -f ${sd_app_cfg_wifi} ] && [ -f /app/bin/wpa_supplicant ] ; then
    if [ "${opt_mode}" = "anyway" ] || [ ! -f /app/userdata/ifcfg.wlan0 ] ; then
        cp -f ${sd_app_cfg_wifi} /app/userdata/ifcfg.wlan0
    fi
fi
```
`opt_mode` comes from `/mnt/sd/.appcfg/<model>/opt` (first line). Use `anyway` to force overwrite even
if a config already exists; otherwise the copy only happens when `/app/userdata/ifcfg.wlan0` is absent
(i.e. a fresh/reset unit). After a run with a non‑`anyway` opt, the script writes `done` into `opt`
to avoid repeating.

`net_cfg` (`re/unpacked/net_cfg`) then reads `/app/userdata/ifcfg.wlan0` and, on `sta` start
(`wifi_mode.sh` → `net_cfg wlan0 gencfg …` + `net_cfg wlan0 start`), turns it into
`wpa_supplicant.conf`. `net_cfg` also references **`/mnt/sd/wifi/ifcfg.wlan0`** directly (strings
at offsets 472‑473), suggesting a second/fallback SD location that doesn't need the model‑named dir.

**`ifcfg.wlan0` file format** (keys confirmed from `net_cfg` strings; shell `KEY=VALUE`):
```
WIFI_SSID=MyHomeWiFi
WIFI_PSK=MyHomePassword
WIFI_KEY_MGMT=WPA-PSK          # WPA-PSK, or NONE for open
WIFI_SECURITY=WPA2-PSK         # WPA2-PSK | WEP | (omit for open)
DHCP=yes
# open net: WIFI_KEY_MGMT=NONE and drop WIFI_PSK
# WEP: WIFI_WEP_KEY0=..., WIFI_WEP_KEY_IDX=0
```
Other recognised keys: `DHCP_DNS NETMASK GATEWAY DNS DNS_SEARCH AUTOIP AUTOIP_TIMEOUT
WIFI_WEP_KEY%d WIFI_WEP_KEY_IDX WIFI_CONNECTED`.

Procedure: power off, insert a FAT32 microSD containing either
`/.appcfg/<model>/ifcfg.wlan0` (+ `/.appcfg/<model>/opt` = `anyway`) **or** try `/wifi/ifcfg.wlan0`,
power on. Helper: `tools/write_ifcfg.sh` (below). Get `<model>` from the device label / a prior
`myinfo.sh img_model`, or just try the `/wifi/` path which needs no model.

- Confirmed: boot copy logic, net_cfg key names, STA→wpa_supplicant flow.
- Needs live test: exact `<model>` string; whether the `/mnt/sd/wifi/ifcfg.wlan0` fallback is read
  without the `.appcfg` dance (precedence inferred from adjacent strings, not proven); FAT label req.

---

## Bind token (device claim / OwnerToken) — note, not needed just for Wi‑Fi

Both AP and QR flows carry a **bind code = `NativeUser.getUsrToken()`** (the logged‑in cloud account's
owner token) in `addDeviceByDeviceAPEx(... bindCode ...)` / QR field `i=`. This is what claims the
camera to a cloud account at pair time (device side: `MsgCt_ProcLinkJoinGroup`,
`Cmd_SetAndAddPeerApDevice`, `ZJ_NotifyPeerDeviceJoinGroupByAP`). **For the user's goal (just get the
camera onto Wi‑Fi so it is reachable on the LAN for RTSP/ONVIF), the bind token is OPTIONAL** — use
the `isOnlySetWiFi` QR form (`f=31`/`f=33`, no `i=`) or the SD file, both of which set Wi‑Fi without
binding to any account. Binding would require a valid Hemeng cloud account/token, which the dead app
can't easily mint.

---

## Portability to the target user's older firmware ("yg rtsp server 1.0", Basic auth)

The target unit's older RTSP banner implies an older firmware/SDK build. Assessment:
- **QR format (`n=/p=/f=/c=`)**: generated by the **app**, not the firmware, and is long‑standing in
  the ZJ/Hemeng SDK → **most portable**. `n=`/`p=` are the stable core; the `f=` region codes may
  differ across SDK versions but Wi‑Fi‑only parsing of `n`/`p` is very likely present. The firmware
  has an "old" QR path too (`TrasOld_StartQRLanSearch`, `ZJ_StartOldQRLanSearch`), so older builds
  still scan QRs. **Try QR first on the old unit.**
- **SD `ifcfg.wlan0`**: `net_cfg` + `app_config.sh` are a long‑standing Fullhan (FH862x) rootfs
  pattern; the `WIFI_SSID/WIFI_PSK` key names are stable → **reasonably portable**, but the
  `.appcfg/<model>/` path depends on the model string, and older builds may use only `/mnt/sd/wifi/`.
  Try both SD paths.
- **AP‑direct Tras P2P**: SDK‑shared in concept but version‑sensitive in handshake/framing, and not
  replicable without the `.so` anyway → not a portable manual option.

Net: methods 1 and 2 are build‑portable in the parts that matter (`n/p` QR fields, `WIFI_SSID/WIFI_PSK`
keys). Method 3 is neither portable nor hand‑replicable.

---

## Confirmed vs. inferred (summary)

Confirmed in app/firmware:
- Open AP `Care-AP<sn>` @192.168.66.1 (`ap_mode.cfg`, `wifi_mode.sh`).
- AP flow = JNI natives → Tras P2P, binary `Cmd_SetAndAddPeerApDevice` (`ZJAPDirectActivatorImpl`,
  `NativeUser`, `libbusiness.so` + `apollo` symbols). No HTTP/JSON Wi‑Fi endpoint exists.
- QR string format `n=SSID&p=PWD[&i=token]&f=<30..33>&c=<country>`, plaintext
  (`ZJQRActivatorImpl.generateQRCode`), parsed by firmware `ZJ_ParseWifiQRCodeString`.
- SD boot‑copy + `net_cfg` key names + STA→wpa_supplicant (`app_config.sh`, `net_cfg`, `wifi_mode.sh`).
- Bind token = owner `getUsrToken()`, optional for Wi‑Fi‑only.

Needs a live test:
- Whether this/older unit enters QR‑scan state on reset (vs AP‑only).
- Exact `<model>` dir and whether `/mnt/sd/wifi/ifcfg.wlan0` is honored without `.appcfg`.
- Exact Tras wire bytes/crypto (only if someone insists on method 3).
</content>
</invoke>
