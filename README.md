# CareCam PTZ (local, no cloud)

Home Assistant integration for **CareCam / Huiyun / YGTek** Wi‑Fi cameras — the
ones set up with the *CareCam Pro* / *Huiyun* apps (the "China Telecom SmartHome"
/ ZJ‑TRAS P2P SDK). It talks to the camera **directly on your LAN, without the
cloud**, using the same protocol the app uses.

> Reverse‑engineered from the app. Confirmed on a YGTek **AJL33PQ0866** (Fullhan
> FH8626V100, dual‑lens). Other models in this family are likely but untested —
> reports welcome.

> **No working app to get the camera onto Wi‑Fi?** Use the in‑browser QR tool:
> **<https://dbuezas.github.io/carecam-ptz/>** — type your Wi‑Fi, show the QR to the
> lens. It runs entirely in your browser (no server, nothing stored, blocked from
> all network access by a CSP). Details and other methods in
> [`firmware/PROVISIONING.md`](firmware/PROVISIONING.md).

## Features

- **Video** – two RTSP streams (main / sub), played by Home Assistant's native
  stream (fast to start).
- **PTZ** – up / down / left / right, with a configurable **step** and **speed**;
  **presets** (go to, plus `carecam.save_preset` / `carecam.delete_preset`
  services); **cruise** (start a patrol made in the app, or stop it); a
  **self-check** button that recalibrates the motors; and a **moving** sensor
  (the camera has no position encoder, so "moving or not" is all it reports).
- **Lens** – switch wide ↔ tele on dual‑lens models.
- **Night vision** – auto / auto (no lamp) / full colour / natural / infrared.
- **White light** (spotlight models only) – on for a set time (**White light
  duration**, like the app's 1/3/6/10‑minute buttons), or off. *Untested: my
  camera has no white light.* Like the app, turning it on sets night vision to Auto.
  The camera can't report this timer back, so the state is tracked by Home Assistant
  (a light turned on in the app is not seen).
- **Resolution** and **frame rate** for the main stream. Several models default to a
  resolution higher than the sensor's real output — e.g. a `GC1054` sensor (native
  1280×720) streaming "1080p" that is just 720p upscaled, with no extra detail.
  Picking the sensor's real resolution here removes that upscaling and, on at least
  one unit, let the frame rate go from 17 to 25 fps while *lowering* encoder CPU use
  (confirmed: 14% → 8% peak). Check your own camera's `Resolution` options (only the
  ones it actually supports are listed) against its sensor before assuming higher is
  better.
- **Image** – orientation (flip / mirror), wide dynamic range.
- **Motion detection** on/off, and the **status LED** on models that have one.
- **App video / App audio** – turn the camera's video and audio off in the CareCam app
  (and its cloud). RTSP, and so Home Assistant, keeps getting video and audio.
- **Speaker** – volume, play stored sounds, and **TTS / audio playback**
  (`media_player`, works with `tts.speak`). A stock camera plays clips at one fixed level
  whatever its volume setting, so the integration scales the audio by the speaker
  volume before sending it (0 % plays nothing). With the
  [`speaker-volume-works`](addons/speaker-volume-works/) add-on the camera applies the volume
  itself, to every sound, and the integration sends clips at full level.
- **Name on video** (OSD text), and a switch to show or hide it.
- **Wi-Fi repeater** – on/off, network name and password, with the
  [`wifi-repeater`](addons/wifi-repeater/) add-on (and `web-page-on-port-80`, which serves its
  settings). The password's state is a mask, never the password.
- **Lights only when watched** – on/off, with the
  [`lights-only-when-watched`](addons/lights-only-when-watched/) add-on (and `web-page-on-port-80`):
  at night the infrared LEDs stay off while no one watches.
- **Local-only mode (blocks the internet)** – one switch cuts the camera off from the internet
  (cloud, phone-home, internet time), with the [`local-only`](addons/local-only/) add-on (and
  `web-page-on-port-80`). Everything local keeps working. Use **Sync clock** to set its time.
- **Sensors** – Wi‑Fi signal, SD card size / free / status.
- **Sync clock** – sets the camera's clock and time zone to Home Assistant's
  (the app may leave it on Beijing time). Press again after a DST change.
- **Maintenance** – reboot and factory‑reset buttons (disabled by default). A factory
  reset also deletes the [add-ons](addons/) (see below).

Everything except video runs over the camera's local command channel; the
current settings are read back from the camera, so entity states are real.

## Motion / person events (use ONVIF)

This integration speaks the vendor (ZJ) protocol, and over **that** protocol the
camera pushes motion/person **alarms to the vendor cloud**, not to the local
channel — so this integration has no motion entity of its own.

But the camera **does emit motion events locally over ONVIF**, with no cloud.
Add it to Home Assistant's built‑in **ONVIF** integration (see
[Alternative: ONVIF](#alternative-onvif-standard-no-token) below) and you get a
local motion `binary_sensor` — confirmed working on the `AJL33PQ0866`
(`binary_sensor.<name>_cell_motion_detection` flips `on` within ~1 s of motion).
ONVIF exposes generic motion only, not the separate person / face classes.

## Not supported

- SD playback, anti‑flicker – not implemented.

Entities for things a model doesn't have (white light, status LED, motion
detection) are not created when the camera reports it lacks them.

## Web page and add-ons (optional)

With root access over the LAN, the camera can do more than the stock firmware. Each
improvement is an add-on, installed from a computer with
`python3 addons/install.py CAMERA_IP install NAMES` (see [`addons/README.md`](addons/README.md)):

- [`start-mods-at-boot`](addons/start-mods-at-boot/) – flashed once from the SD card, so the
  other add-ons start at every boot.
- [`web-page-on-port-80`](addons/web-page-on-port-80/) – a web page on the camera itself
  (`http://CAMERA_IP/`): live video, PTZ, lens, presets, settings, and a configuration backup (export and import,
  the add-ons' settings included) ([`webapp/`](webapp/README.md)).
- [`onvif-zoom-switches-lens`](addons/onvif-zoom-switches-lens/) – ONVIF zoom switches the lens.
- [`speaker-volume-works`](addons/speaker-volume-works/) – the speaker volume really applies;
  volume 0 silences everything, power-on prompts, siren and doorbell included.
- [`better-voice-prompts`](addons/better-voice-prompts/) – clear spoken prompts instead of tones.

A factory reset deletes `/app/userdata`, and the add-ons with it; the flashed boot hook and the
voice prompts stay. Install the add-ons again with `addons/install.py`.

Also in this repo: [`decode/PROTOCOL.md`](decode/PROTOCOL.md) (the camera's command protocol),
[`firmware/`](firmware/README.md) (how the firmware works, and my camera's flash dumps,
redacted, in [`firmware/original`](firmware/original/README.md)).

## Install

### Option 1: [HACS](https://hacs.xyz/) link

1. Click [![Open your Home Assistant instance and open a repository inside the Home Assistant Community Store.](https://my.home-assistant.io/badges/hacs_repository.svg)](https://my.home-assistant.io/redirect/hacs_repository/?owner=dbuezas&repository=carecam-ptz&category=integration)
2. Click **Download**.
3. Restart Home Assistant.

### Option 2: [HACS](https://hacs.xyz/) custom repository

1. **HACS → ⋮ → Custom repositories**.
2. **Repository:** `https://github.com/dbuezas/carecam-ptz`, **Category:** Integration, then **Add**.
3. Search for `CareCam`, click **Download**.
4. Restart Home Assistant.

### Option 3: Manual copy

1. Copy `custom_components/carecam` into your Home Assistant `config/custom_components/`.
2. Restart Home Assistant.

### Set up

1. **Settings → Devices & services → Add integration → CareCam.**
2. Enter the camera **host/IP** and its **owner token** (see below). RTSP
   username / password / port default to `admin` / `admin123456` / `8554`.

### RTSP username / password

Video uses the camera's built‑in RTSP server. Its login is a **firmware
default baked into the camera** — it is **not** in the app or the diagnostics
export. On this model (YGT `AJL33PQ0866`) it is `admin` / `admin123456`, which
the integration pre‑fills. **Other models in this family use different hardcoded
RTSP passwords**, so if video fails, the credentials are the likely cause.
**If `admin` / `admin123456` is rejected, try the factory super‑user
`super` / `anjiasuper`** — it has full access and works over RTSP and ONVIF.
Otherwise try known defaults for your model, or check
`rtsp://<user>:<pass>@<ip>:8554/profile0` in VLC to confirm before entering them
here. `tools/extract_credentials.py` reads both users straight off your own
camera. (PTZ, settings, TTS etc. do **not** use these — they use the owner token.)

> The `super` account is the same on every unit of a model (not something you
> set), so it's also a security weakness — keep the camera off the internet.

### Alternative: ONVIF (standard, no token)

These cameras also speak **ONVIF on port 6688 out of the box**, with the same
`admin` / `admin123456`. So you can add the camera to Home Assistant's built‑in
**ONVIF** integration (or Frigate, or any NVR) with no owner token at all — you
get the video, a motion sensor and PTZ over the standard protocol. This custom
integration adds the vendor‑only extras on top — including the **wide↔tele lens
switch on dual‑lens models, which stock ONVIF can't do** — plus presets, OSD, motion
toggle, speaker, sounds and clock sync. (On a modded camera, ONVIF zoom does switch the
lens: see [`addons/onvif-zoom-switches-lens`](addons/onvif-zoom-switches-lens/).) See [`firmware/README.md`](firmware/README.md#onvif--a-standard-protocol-enabled-by-default).

### Getting the owner token

Local login uses the camera's *owner token* — the credential the app receives
when the account is bound to the camera. Two ways to get it:

**Easiest — pull it off the camera over your LAN (no app):**

```sh
python3 tools/extract_credentials.py <camera-ip>
```

[`tools/extract_credentials.py`](tools/extract_credentials.py) reads the token
(and the RTSP/ONVIF users) straight from a camera **you own**, using the
firmware's debug port. No phone app and no prior token needed. See
[`firmware/README.md`](firmware/README.md#credentials-and-how-to-extract-them)
for how it works.

**From the app — log / diagnostics export:**

1. In the **CareCam Pro** (Huiyun) app, open the device and trigger the log
   export / feedback‑with‑logs feature (it collects the device's config and
   logs into an archive you can share/save — e.g. a `log.tar.gz`).
2. Open the archive and find **`groupcfg.db`** (under `SDKFlashLog/ZJCONF/config/`).
   Despite the `.db` name it is plain **JSON**.
3. Copy the value of **`"OwnerToken"`** (a ~32‑character string). Paste it into
   the integration's *Owner token* field.

The same archive also confirms the camera's local IP and DID if you need them.

> Why manual: the token is normally issued by the vendor cloud at pairing time,
> so it is extracted once. The script above is the cloud‑free way to get it.

## Notes

- Give the camera a fixed IP in your router so the address doesn't change.
- The RTSP server has a well‑known default password and the camera exposes
  telnet — keep it off the internet / on a guest network.

## License

MIT
