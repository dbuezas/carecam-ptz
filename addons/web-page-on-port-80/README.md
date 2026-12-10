# web-page-on-port-80

**What it improves:** a web page on the camera itself, at `http://CAMERA_IP/`. Live video, PTZ, the lens
switch, presets, settings and sounds, with no app and no cloud.

The page and its bridge are in [`../../webapp`](../../webapp/README.md) (code, build, details). This add-on
installs them:

| On the camera | What it is |
|---|---|
| `/app/userdata/carecam_ws` | the bridge: serves the page, relays the camera's protocol over WebSocket, and answers `GET /addons` |
| `/app/userdata/index.html` | the page (one file) |
| `/app/userdata/boot.d/web-page-on-port-80.sh` | its boot step: `carecam_ws 80 index.html`. Log: `/tmp/cw.log` |

Install: `python3 addons/install.py CAMERA_IP install web-page-on-port-80` (needs `start-mods-at-boot` to
survive a reboot). To use another port, edit the boot step; the Home Assistant integration then no longer
finds `GET /addons` (it asks port 80), so it scales TTS itself even with `speaker-volume-works`.

Remove: `python3 addons/install.py CAMERA_IP remove web-page-on-port-80`.
