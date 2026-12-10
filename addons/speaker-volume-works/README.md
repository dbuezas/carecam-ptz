# speaker-volume-works

**What it improves:** the speaker volume set in the web page, Home Assistant or the app really changes
the speaker: voice prompts, sounds, Home Assistant TTS. On a stock camera everything plays at full level.

## Why it was broken

The page, Home Assistant and the app set the volume with ZJ `34B0`. apollo stores it (0-100, at
`0x33951c`) and shows it back, but never applies it to the speaker. At start it applies another config
value (normally 100). The level that really counts (0-31, at `0x32c624`) is set by apollo's `dc2a0`,
which the debug console's `audio_vol_out N` calls.

Worse, every time apollo sets up audio output (several times at power-on, before each prompt) it sets
the level again from that config value (getter `0x49750`, used only there), so the power-on prompt was
always at full level.

## How

Two parts, both with `apatch` ([`../shared/apatch`](../shared/apatch/)), in RAM only:

1. **Patch `savedvolume`:** the getter `0x49750` returns the saved volume instead. So apollo's own audio
   setup uses it, and nothing jumps back to full level. apollo loads the saved volume only at about 16 s,
   after the power-on prompt is set up. Until then the patch (and the watcher) use the last run's volume,
   which the watcher keeps in `/app/userdata/volume` (written only when it changes).
2. **Watcher `apatch PID volume`:** apollo never applies a *change*, so this stays running and reads both
   numbers through `/proc/PID/mem` (every 0.2 s for the first 2 minutes after boot, then every 2 s).
   When `volume × 31 / 100` (apollo's own mapping) differs from the level, it runs
   `/app/bin/cmd audio_vol_out` with it.

**Volume 0 = silent.** The lowest level is still audible. So at volume 0 the watcher also points the
prompts folder `/app/res/wav` to `voice_off`, where every sound is silence (prompts, siren, doorbell), and
back to `voice_on` above 0. That link is made by [`better-voice-prompts`](../better-voice-prompts/):
without it, volume 0 is only the lowest level. The link is on
flash, so a camera left at 0 is silent from the next power-on: set it to 0 before you carry it into a
sleeping room. It is not touched in the first 25 s after boot (apollo loads the saved volume at about
16 s; before that it reads 0).

**Factory reset.** The reset deletes `/app/userdata` (the add-ons with it). The watcher sees `boot.sh`
disappear and puts the link back to `voice_on` first, so the set-up prompts (QR code, WiFi) are heard.
After the reset, install the add-ons again. The new voices and the flashed hook stay.

Why a watcher: no code refers to `0x33951c` with a plain pointer, so the setter cannot be hooked. On
another apollo version both parts refuse and change nothing (`/tmp/volume.log`).

The Home Assistant integration asks the bridge of [`web-page-on-port-80`](../web-page-on-port-80/)
(`http://CAMERA_IP/addons`, port 80) whether this add-on is installed, and then sends TTS at full level, so
the volume is not applied twice. Without that bridge it scales TTS itself, and the volume is applied twice.

## Install / remove

```sh
python3 addons/install.py CAMERA_IP install speaker-volume-works
python3 addons/install.py CAMERA_IP remove speaker-volume-works
```

Set the volume above 0 before you remove it: after that nothing moves the prompts link, and at `voice_off`
the prompts would stay silent.

On the camera: `/app/userdata/apatch` and `/app/userdata/boot.d/speaker-volume-works.sh`.

## Tested

On my unit, 2026-12-11, by ear: page at 100 then 10, the second clip much quieter. Volume 40 and reboot: "Connecting." and
"Connected." both at the same, middle level. Volume 0 and reboot: silent. Reset simulated by hiding `boot.sh`: the link
went back to `voice_on`.
