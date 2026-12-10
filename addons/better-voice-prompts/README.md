# better-voice-prompts

**What it improves:** clear spoken prompts ("Connecting.", "Connected.", "QR code scanned.", ...)
instead of tones and odd phrases. With [`speaker-volume-works`](../speaker-volume-works/), volume 0 silences them.

The camera plays its prompts from `/app/res/wav` (writable JFFS2, 512 KB): 16-bit PCM WAV, 8 kHz, mono.
They play at full level unless `speaker-volume-works` is installed, and the app has no setting to turn them
off. This folder replaces them with my male voice from icsee-ptz, and adds a silent set.

## When each one plays

From the sound files `apollo` and `noodles` hold open during boot, and from the unpacked `apollo` (its state
names sit next to the file names). Only `welcome` and `wifi_on` were speech in the stock set.

| File | When | Stock | Now |
|---|---|---|---|
| `welcome` | power-on (about 17 s of uptime) | "Welcome to use." | "Connecting." |
| `wifi_on` | WiFi connected (about 4.6 s later) | "Okay." | "Connected." |
| `wifi_unknown` | no WiFi set up yet (`APL_SHOWSTAT_WIFI_TOBE_CONFIG`) | tone | "Waiting for connection." |
| `op0` | a QR code was read (`zj_qrcode_parse`) | tone | "QR code scanned." |
| `reset` | reset button held (`APL_SHOWSTAT_RESET`) | tone | "Restoring factory settings." |
| `upgrade` | firmware update (`APL_SHOWSTAT_UPGRADE`) | tone | "Updating firmware." |
| `prompt` | the audio-output setup callback (volume, 8 kHz/16-bit): most likely the app's talk-back | tone | stock |
| `beep` | alarm siren | 8.6 s | one 4.3 s cycle (the stock file is that cycle twice, 99.99 % equal) |
| `doorbell` | doorbell sound | sound | stock |

All clips are made with the voice pipeline of my
[icsee-ptz](https://github.com/dbuezas/icsee-ptz) prompts (`fw-addons/xm530/voices`), as 16-bit WAV. The stock files are in `../../firmware/original/mtd5_res.bin`
(and in your own card backup, `backup/mtd5.bin`).

## Silent at volume 0

`setup.sh` (run on the camera, as root, by `install.py`) renames `/app/res/wav` to `voice_on`, writes `on/*.wav` into
it, makes `voice_off` (a 0.1 s `silent.wav`, every sound linked to it: prompts, siren, doorbell) and makes
`/app/res/wav` a link to `voice_on`. [`speaker-volume-works`](../speaker-volume-works/) moves that link:
volume 0 → `voice_off`, anything else → `voice_on` (the lowest speaker level is still audible, so this is
what makes 0 silent). The link is on flash, so a camera set to 0 is silent from power-on.

Space: `/app/res` was 98 % full after the stock prompts. JFFS2 frees a deleted file's room only later,
so writing a new file right after deleting a bigger one can still fail with "No space left": `setup.sh`
writes the shorter `beep.wav` first.

## Install

```sh
python3 addons/install.py CAMERA_IP install better-voice-prompts
```

It copies this folder to `/tmp/voices` on the camera and runs `setup.sh`. It does not need
`start-mods-at-boot`: the files stay in `/app/res`, and survive a factory reset.

Remove: the stock clips are overwritten, so there is no automatic way back. Write `/app/res` back from your
card backup (`backup/mtd5.bin`).
