# Add-ons

Optional improvements for the CareCam (Fullhan FH8626V100). Each one is a folder with its own README.

| Add-on | What it improves |
|---|---|
| [`start-mods-at-boot`](start-mods-at-boot/) | **Needed by the others.** Makes the camera start the add-ons at every boot. Flashed once, from the SD card, from a backup of *your own* camera. |
| [`web-page-on-port-80`](web-page-on-port-80/) | A web page on the camera itself (`http://CAMERA_IP/`): live video, PTZ, lens, presets, settings. |
| [`onvif-zoom-switches-lens`](onvif-zoom-switches-lens/) | ONVIF zoom switches the lens: zoom in = tele, zoom out = wide (Home Assistant ONVIF, NVRs). |
| [`speaker-volume-works`](speaker-volume-works/) | The speaker volume set in the page, Home Assistant or the app really changes the speaker (stock: always full level). Volume 0 = silent, power-on prompts, siren and doorbell included (with `better-voice-prompts`). |
| [`better-voice-prompts`](better-voice-prompts/) | Clear spoken prompts ("Connecting.", "Connected.", ...) instead of tones. Does not need `start-mods-at-boot`. |
| [`wifi-repeater`](wifi-repeater/) | The camera repeats its Wi-Fi as a second network, on the same home network: clients get home addresses, `.local` names work. Set its name and password with `install.py CAMERA_IP repeater NAME`. |
| [`lights-only-when-watched`](lights-only-when-watched/) | At night the infrared LEDs stay off while no one watches the video and nothing is recorded; they come on within 0.1 s when someone does. On once installed. |
| [`local-only`](local-only/) | One switch cuts the camera off from the internet: no cloud, no phone-home. Everything local keeps working, the repeater's clients too. Off by default; a factory reset turns it off. |

**Recommended** (what runs on my own camera): `start-mods-at-boot`, `web-page-on-port-80`, `onvif-zoom-switches-lens`,
`speaker-volume-works`, `better-voice-prompts`, `wifi-repeater`, `lights-only-when-watched`, `local-only`.

Tested on my own camera (2026-12-11). On another firmware version the tools check first and refuse
instead of guessing: see each README.

## Install

1. Flash `start-mods-at-boot` once, from the SD card: [its README](start-mods-at-boot/README.md).
   It first copies every flash partition of the camera to the card: keep that backup.
2. From this computer, on the same network as the camera:

   ```sh
   python3 addons/install.py CAMERA_IP install web-page-on-port-80 onvif-zoom-switches-lens speaker-volume-works better-voice-prompts
   python3 addons/install.py CAMERA_IP status
   python3 addons/install.py CAMERA_IP remove onvif-zoom-switches-lens
   ```

   It builds what is missing (needs `arm-linux-musleabihf-gcc` and `bun`), serves the files to the
   camera and copies them with the camera's own `wget`. Each add-on starts right away; no reboot needed.

## Factory reset

A factory reset deletes `/app/userdata`: the add-ons, `boot.sh`, the saved root password and the camera's
settings (`ipc.db`). The flashed hook (`start-mods-at-boot`) and `/app/res` (the voice prompts) stay. After
the camera is set up again, install the add-ons again with `install.py`; no new flash is needed. Their settings
are gone with them (the Wi-Fi repeater's name and password too), so a reset camera can be given away.

## How they fit together

- `start-mods-at-boot` adds one file to the read-only app partition: `/app/abin/app_post.sh`, which
  the stock `start.sh` runs after `apollo`. It runs `/app/userdata/boot.sh`.
- `/app/userdata` is writable and survives reboots. `boot.sh` runs each add-on's boot step,
  `/app/userdata/boot.d/<add-on>.sh`. To turn one off by hand: delete its file there and reboot.
- The bridge of `web-page-on-port-80` answers `GET /addons` with the installed add-ons, one per line.
  The Home Assistant integration uses it (with `speaker-volume-works` it stops scaling TTS itself).
- The same bridge serves the config file of each add-on with settings: `GET /addon/NAME` answers its `key=value`
  lines, and a `PUT` with some `key=value` lines changes those keys (no login, like the rest of this camera); an empty value (`key=`) means the add-on's default. NAME is
  `wifi-repeater`, `lights-only-when-watched`, `local-only`, or `light-pins` (the light pins panel of
  `lights-only-when-watched`). The add-ons reread their files by themselves. The web page and Home Assistant use it
  for their switches; it answers 404 while the add-on is not installed.
- [`shared/apatch`](shared/apatch/) is the small tool that `onvif-zoom-switches-lens` and
  `speaker-volume-works` use: it reads and patches the running `apollo` in RAM, never on flash.

## Access

`install.py` uses the camera's root shell: the port-1300 command channel sets a root password, then
telnet (see [`../firmware/README.md`](../firmware/README.md)). The camera saves that password in
`/app/userdata/shadow`, so it stays after a reboot. That changes nothing for safety: anyone on the
network can set it the same way. Keep the camera on a trusted or guest network.
