# FH8626V100 (YGT AJL33PQ0866 / ANJIA) firmware control surface — static analysis

Static analysis of the firmware dumps in [`original/`](original/): the SquashFS rootfs
(`mtd6_app.bin`), the config DBs (`mtd4_data.bin`) and the U‑Boot env (`mtd1_ubootenv.bin`).
To reproduce: unpack `mtd6_app.bin` with `unsquashfs`, then `upx -d` each `/app/abin/*`
binary (they are all UPX 3.94 packed — that is why `strings` alone finds nothing).

## Biggest corrections to the existing README/PROTOCOL
1. **All `/app/abin` binaries are UPX 3.94 packed.** That is why `strings apollo` found
   nothing. `upx -d` reveals a full RTSP + ONVIF stack. (`brew install upx squashfs`.)
2. **The RTSP/ONVIF password is NOT computed in apollo — it is stored (obfuscated) in the
   config DB.** It is in `/app/userdata/ipc.db` (seeded from `*_ipc_def.db`), obfuscated as
   base64(bitwise-NOT("key=value")) with a 1-byte length prefix:
   - `user_name[0]=super` / `user_password[0]=anjiasuper`
   - `user_name[1]=admin` / `user_password[1]=admin123456`
   `anjiasuper` is the model-specific super-user; this is why `admin123456` fails on other
   models (different DB), not because it's derived. apollo reads them via
   `apl_rtsp_get_user_password`.
3. **Port 6688 is apollo's ONVIF/HTTP service port (`onvif_port`, default 6688), not a
   dedicated "snapshot" port.** The JPEG snapshot is one HTTP endpoint on that same server
   (`service_jpeg_capture`). ONVIF SOAP + snapshot share 6688, authed with the same
   admin/admin123456 (Basic/Digest).
4. **The port-1300 / port-843 channel is implemented in `noodles`, not apollo.** noodles also
   serves the port-843 Flash cross-domain policy. (It was thought to play the boot voice; the prompt files are named in `apollo`'s code: see `../addons/better-voice-prompts/README.md`.)

## 1. RTSP
- Server in `apollo` (`rtsp_start/stop`, `rtsp_listen_thread`, basic/digest/uri auth).
- **Port: default 8554**, DB key `rtsp_port` (`myinfo.sh:258`, `db_util … -n rtsp_port -d 8554`);
  apollo console `get_rtsp_port`, `get_rtsp_url [0|1|2]`.
- **Enable:** no `rtsp_enable` default key → RTSP starts by default. Runtime on/off via apollo
  console `rtsp_start`/`rtsp_stop` (local only, §4). Persistent disable = needs live test.
- **Credentials:** correction #2. Change on-device via apollo console
  `db_set user_password 1 <new>` (or edit ipc.db offline). Read with
  `db_get -f /app/userdata/ipc.db -k 'user_password[1]'`. Requires root shell.

## 2. ONVIF — compiled in, ENABLED BY DEFAULT
- Full ONVIF stack in apollo (device/media/events/imaging/ptz/analytics/deviceIO WSDL,
  WS-Discovery `onvif_hello/bye`, `Onvif server start`, profiles `profile_token[0..2]`,
  `onvif_scope[0..6]`).
- **Port: default 6688**, DB key `onvif_port` (`myinfo.sh:265`). Console `get_onvif_port`.
  Reachable by default with admin/admin123456.
- **Enable:** console `onvif_start`/`onvif_stop`. No `onvif=yes` env var on this unit; this
  build reads `onvif_port` from ipc.db. Persistent disable flag not found → needs live test.
- **Anonymous ONVIF:** apollo checks flag file `/home/dis_onvif_auth`. Creating it should
  disable ONVIF auth; `/home` is tmpfs so it won't survive reboot. Effect = needs live test.

## 3. Port-1300 `<SYSTEM>` + WRITEENV/READENV channel (in `noodles`) — CONFIRMED
Request `<X>…</X>` → reply `<X_ACK>…</X_ACK>`. Verb set (strings in noodles):
`SYSTEM` (blind root shell), `SYSTEMEX`, `READENV`, `WRITEENV`, `UPGRADE`, `DOWNLOAD`,
`UPLOAD`/`UPLOAD_REQUEST`, `BURNMAC`, `BURNSN`, `READSN`, `CHECKSTATUS`, `CHECKSUM`, `CAP`,
`QRCODE`, `YGDEVINFO`, `YGMP_CMD`, `YGMP_SVR`, plus info tags
`MODEL/VER/NVER/HARDWARE/SENSOR/IP/MAC/CMAC/EMAC/SN/CID/VENDOR/PRODUCTNO/DEVMODEL/RUNTIME/LISTENPORT/SUBDEV/IVS/TYPE`.
ENV mechanism (confirmed strings):
- `<READENV>key</READENV>` → `<READENV_ACK>key=value</READENV_ACK>` (`readenv[%s=%s]`)
- `<WRITEENV>key=value</WRITEENV>` → `<WRITEENV_ACK>ok</WRITEENV_ACK>` (`writeenv[%s=%s]`)
- Operates on U-Boot env / apenv (`_ut_uboot_env_parse`, `_ut_apenv_set/_get/_list`,
  `keep_env`, `bak_apenv`). So port 1300 = unauthenticated persistent env read/write on top
  of the known `<SYSTEM>` RCE.

## 4. Useful toggles — apollo internal console (CONFIRMED command names)
Reached via on-device `cmd`/`dcmd` client over apollo's abstract unix socket `@cmd_server` —
LOCAL only, run from a root shell (port-1300 `<SYSTEM>` or telnet). Help table:
- RTSP: `rtsp_start`, `rtsp_stop`, `get_rtsp_port`, `get_rtsp_url [0|1|2]`, `list_rtspc`
- ONVIF: `onvif_start`, `onvif_stop`, `get_onvif_port`, `onvif_eua`
- FLV server: `flvs_start`, `flvs_stop`, `list_flvc`
- Config DB: `db_set <key> [<group> <value>]`, `db_get`, `db_get_default`, `db_list`
- Video: `set_video_ppt <chid> <encode><width><height><fps><bitrate><gov>`, `get_video_ppt`,
  `set_fps`, `set_video_gov`, `set_vbuf_size`, `crop`
- Day/Night + IR + white light: `daynight_mode [0,1,2]`, `light_mode [0,1,2]`,
  `white_light [0|1]`, `light_ctrl [0|1]`, `set_n2d_value/gain`, `set_d2n_thre`,
  `getSmartirConfig`
- Rotate/mirror/flip: `set_rmf <rotate> <mirror> <flip>`
- OSD: `set_osd <content>`, `osd_start`, `osd_stop`, `enable_osd_dbg [0|1]`
- Motion/human/face/vehicle: `md_sensitivity`, `md_cells`,
  `human_onoff/face_onoff/vehicle_onoff [0|1]`, `human_mode`, `human_set_thresh`, track 0/1/2
- PTZ: `ptz_getpos`, `ptz_speed`, `ptz_stop`
- Audio: `audio_vol_out/in`, `audio_micvol_in`, `audio_hpf/agc/aec/ns/ao_ns`
- GPIO/LED/IR: `get_gpio_val`/`set_gpio_val [gpio] [0|1]`, `set_alarm_light`, `set_heater`
- Time: `set_tz <tz> <daylight>`, `get_tz`; Watchdog: `wdt_stop/start`, `runtime`

Persisted media params in ipc.db (via `db_set`): `venc_bitratelimit[0]=768/[1]=384`,
`venc_frameratelimit=16.66`, `venc_quality=70`, `venc_ratecontrolmode`,
`venc_h264govlength`, resolution `vsrc_width/height[0]=1280/720`,
OSD `osd_cfg_plaintext[1]=FHD IPC`, `aenc_volume=100`.
Plain-text config in `/usr/prodid_cur/config/`: `board.cfg` (`audio_vol=31`,
`gpio_white_light=23`, `gpio_infrared=25`, `gpio_ircon=18/ircoff=60`, PTZ pwm pins/ranges)
and `app.cfg` (`cloud_enable=yes`, `cloud_zj=yes`, `human_detect=yes`, `motion_track=yes`,
`rec_mode=by_cloud`).
Reboot/factory reset: 16668 JSON 3412/3416 (PROTOCOL.md) or `<SYSTEM>reboot</SYSTEM>`.

**Telnet (port 23):** apollo gates it — strings `telnetd started/stopped`, `telnetd_enable`,
`/tmp/dbg_telnet`, inetd `tcp wait root /sbin/telnetd /sbin/telnetd -w10`, check
`awk '/^23/' /etc/inetd.conf | grep telnetd`. Controlled by env/flag `telnetd_enable` +
runtime file `/tmp/dbg_telnet`. Persistent enable via `<WRITEENV>telnetd_enable=1` is
plausible, needs live test.

## 5. U-Boot env (mtd1) — CONFIRMED
```
bootcmd=run bootargs_run; run set_gpio; kload; bootm a1000000
bootdelay=0            console=ttyS0,115200   baudrate=115200
mtdparts=spi_flash:64k(bootstrap),64k(uboot-env),192k(uboot),3M(kernel),512k(data),512k(res),-(app)
ubootpwd=uboot         <-- U-Boot console password is literally "uboot"
dual_lense=3.6:12.0    ethaddr/phymode=RMII/mem=39M   serial#/cid/uuid (device identity)
set_gpio=gpio 23 out 1; gpio 0..60 out 0
```
Knobs: `ubootpwd` (shell pw), `bootdelay` (0=no interrupt window), `bootcmd`/`bootargs_run`
(kernel cmdline), `prodid` (selects `/app/prodid/<id>` config set), `bootid`, `random_mac`.
NOTE: `app_check_setting.sh` runs every boot and re-syncs `ubootpwd`, `bootdelay`,
`mem console mtdparts …` from `/app/sysinfo/uboot_env` and reboots on mismatch — so persistent
uboot-env edits are reverted unless you also change `/app/sysinfo/uboot_env` (read-only
SquashFS).

## 6. PSIA / web UI — present in UI, NO server found in /app
- GoAhead-style web UI in `/app/www` (`route.txt`/`auth.txt`, `index.html`) calls `/PSIA/*`:
  `/PSIA/System/deviceInfo`, `/PSIA/System/Network/interfaces/`,
  `/PSIA/Security/AAA/users` (CVE-2026-51403/51406 cred-leak endpoint),
  `/PSIA/YG/UserPermission`, `/PSIA/YG/netWork/{DDNS,email,ftpc,UPNP,wireless,getAllPort}`,
  `/PSIA/YG/videoSetting/0/capabilities`, `/PSIA/Security/webCertificate`.
- BUT no /app binary contains the string `PSIA` (0 hits in all 5 unpacked binaries). DB has
  `http_ports[0]=80`, `https_port=443`, but the observed open ports were 23/843/1300/6688/8554/16668
  with **no port 80**. The web/PSIA server (GoAhead `webs`) would be in the kernel initramfs
  (mtd3, XZ at 0x3674) which was not cleanly carved. **PSIA is NOT confirmed reachable on this
  AJL33PQ0866 build — needs a live `curl http://cam/PSIA/Security/AAA/users` and a port-80
  check.** Treat the PSIA cred-leak CVE as a different-model finding until tested.

## Confidence
- Confirmed in binary/config: UPX packing; RTSP+ONVIF in apollo; ports 8554/6688; creds
  admin/admin123456 + super/anjiasuper in ipc.db; 1300 verbs incl. READENV/WRITEENV in noodles;
  843 socket policy; apollo console command list; ubootpwd=uboot; telnet gating;
  /home/dis_onvif_auth; all DB/board/app keys.
- Needs live test: persistent RTSP/ONVIF disable; effect of /home/dis_onvif_auth; telnet via
  WRITEENV telnetd_enable=1; whether /PSIA and port 80 answer on this unit; exact db_set arg
  order for changing a credential.
