# carecam-web — a small web app for my CareCam, served by the camera itself

A port of my `cam-web` page (for XM/Sofia cameras, in my icsee-ptz repo, `fw-addons/shared/webapp`) to the CareCam (Fullhan FH8626V100,
model AJL33PQ0866). Same look and layout, same joystick, digital zoom, players and "one wanted state" design; the
protocols underneath are the CareCam's: ZJ commands (TCP 16668, see `../decode/PROTOCOL.md`), the camera's own
RTSP server for the video, and its ONVIF server (6688) only to read the video encoders' real settings. The page
talks to all three through `carecam_ws`, a tiny WebSocket bridge that runs on the camera and also serves the page.
The bridge also answers `GET /addons` with the installed [add-ons](../addons/), one per line (the files in
`/app/userdata/boot.d`); the Home Assistant integration reads it. It also serves the add-ons' config files
(`GET`/`PUT /addon/NAME`, described in [`../addons/README.md`](../addons/README.md#how-they-fit-together)).

It behaves like an app, not a page: the layout fills the visible viewport and never scrolls; the picture takes the
space that is left, with a toolbar under it; the settings open in a side panel (wide screens) or a bottom sheet
(portrait). "Add to Home Screen" opens it full screen.

## What it does

- Login with the camera's **owner token** (the vendor app's OwnerToken, the same one the Home Assistant integration
  uses). The page asks for it; it is kept in sessionStorage, or localStorage with "Remember me", never in the page
  file. A refused token signs out with the camera's answer; anything else is retried with backoff.
- Live video, Main (`profile0`, 1280x720), Sub (`profile1`, 640x360) or Low (`profile2`, 640x360 5 fps). The page
  speaks RTSP itself over the bridge (`src/rtsp.ts`): OPTIONS, DESCRIBE with Digest (or Basic) auth as the server
  asks, SETUP of the video track with `interleaved=0-1`, PLAY, GET_PARAMETER keepalives within the session timeout,
  TEARDOWN on close. RTP H.264 (single NAL, STAP-A, FU-A) becomes Annex B access units, SPS/PPS in front of each
  key frame (from the stream, else from `sprop-parameter-sets`), size from the SPS, frame rate from the RTP clock.
  The frames go to cam-web's players unchanged (`src/sinks.ts`, `src/mp4.ts`, `src/codec.ts`): WebCodecs on
  https/localhost pages, else MSE fragmented MP4 (the plain-http page the camera serves). `?mse` forces MSE.
  The RTSP login is the camera's public factory default (`admin` / `admin123456`). The stream stops while the tab
  is hidden. The stats line shows fps, bitrate, player and lag. RTSP has no "key frame now" request, so after a
  skip the players wait for the next key frame.
  **Sound** (speaker button): the camera's G.711 audio track, set up on the same RTSP session (interleaved channels
  2-3) and decoded in the page (`src/audio.ts`); off at each page load, because a browser plays sound only after a
  click. A camera with no audio track just plays without sound.
  A key frame whose SPS/PPS differ from the last one (a new resolution, frame rate or smart encoding, set here, in
  Home Assistant or in the vendor app) is handed to the same player (`reformat`: a new init segment into the same
  MSE SourceBuffer, or the same WebCodecs decoder configured again). Making a new player each time took a new
  hardware decoder each time, and after a few quick changes Chrome on Android hung the whole tab.
- Lens buttons W / T on the picture (`3450`), on cameras with two lenses; the chosen one is the config's.
- Self-healing, as in cam-web: the command connection and the video pipeline each have one wanted state and are
  rebuilt when they die (connection closed, no frame for 3 s, the MSE playhead stuck, decoder error), with backoff
  1, 2, 4 ... 10 s, and at once when the page becomes visible.
- Digital zoom on the picture (wheel or pinch, drag to pan, double click), kept per camera.
- PTZ (when `InAIIoT.PTZAbility` is set): the thumb joystick. The camera has 4 directions (no diagonals), so the
  angle picks one of 4 (90 degree sectors) and the distance one of 4 step sizes (ZJ Step 2, 4, 6, 10). It never
  sends "turn until stopped" (Step 360): a stop lost or late on the one ZJ session made the camera spin a whole
  turn. Each command is a small `3428` PTZType 0 step that ends by itself; while the thumb is held the step is sent
  again at 60 % of its run (a new step replaces the running one, so the motion is continuous); on release nothing
  more is sent and the camera stops within one step. A stop (PTZControl 0) still goes out as a courtesy, but
  nothing depends on it. Measured with 34c4: Speed has no effect on these moves; a pan step lasts about
  0.05 + 0.3 * sqrt(Step) s, a tilt step about a third of that. `?nohalt` drops the courtesy stop and `?ptzlog`
  logs each command (for testing).
  PTZ tab: invert either axis (per camera, in this browser), presets (go to / save current / delete: `3428`
  PTZType 1, `3422`), cruises (start / stop: `3428` PTZType 2 / 3) and the motors' self-check (`3448`).
- Settings apply live, no Save button (cam-web's `Editor`: one wanted value per tab, one request at a time, a
  failed save reads the tab again). Values are read from the config (`331c`) each time a tab opens. A slider sends
  1 s after it is let go (or after the last arrow key), never while it is dragged.
  - Image: lens wide/tele (`3450`), night vision (`342e`), orientation (`341a`), WDR (`346e`), name on video
    on/off (`34d0`, the camera sends no reply) and the name (`341c`).
  - Video, for each stream (Main, Sub, Low): resolution, codec (when the camera has more than one), frame rate,
    bitrate cap, rate control (CBR/VBR), key frame interval and smart encoding, all set with `3418`
    (`src/video.ts`). Resolution, frame rate, bitrate and key frames are read from ONVIF
    (`GetVideoEncoderConfigurations`, `src/onvif.ts`): the config does not follow the sub stream's frame rate and
    has no Low stream. The rest comes from the config. Without ONVIF the config alone is used (Main and Sub). The
    camera answers OK even to values it does not support and keeps its own, so after each change both are read
    again, and a value that did not stick shows an error and goes back.
  - Audio: speaker volume (`34b0`; the camera applies it only with the
    [`speaker-volume-works`](../addons/speaker-volume-works/) add-on, and then 0 silences every sound), app video / app audio (`341e` / `3434`, these only switch the vendor app's
    stream; RTSP keeps working), play one of the camera's sounds (`34a0` list, `34a4` play).
  - Detection: motion detection and status LED (`3432`), when the camera has them.
  - Device: model, firmware, camera time, WiFi and signal, IP, MAC, SD card, the RTSP URL; set the time from this
    computer (`343c`); reboot (`3412`, with a confirm). There is no factory reset, format or WiFi setting.
    **Open ports**: every port open to the network, as the camera's own kernel lists them (`carecam_ws` `GET /ports`),
    with the program that opened each and, in brackets, what it is believed to be. Below
    them, the switches of the installed add-ons (Wi-Fi repeater, lights only when watched, local-only mode), and with
    `lights-only-when-watched` the light pins panel (infrared LEDs and IR-cut filter by hand). Last, the
    configuration backup: *Export* saves the Image, Video, Audio and Detection tabs and the add-ons' settings
    (`addon:NAME`) in one JSON file, read with the tabs' own code. **The file includes the Wi-Fi repeater's
    password.** *Import* shows which sections differ and applies the ones picked, through the same code as the tabs.
    A tab's values the file does not have stay as they are; an add-on's keys the file does not have go back to their
    default, so the add-on ends up as the file says. Sections the camera lacks are skipped.

Note: the camera seems to keep one ZJ session per token: another client's login (the Home Assistant integration,
the vendor app) can end the page's session. The page reconnects by itself (and so does the integration).

## Files

| File | What |
|---|---|
| `src/zj.ts`, `src/aes.ts` | ZJ client: 8-byte header + JSON, login, one command at a time; AES-128-CBC in plain JS (the camera's plain-http page has no `crypto.subtle`) |
| `src/rtsp.ts`, `src/md5.ts` | RTSP client and RTP H.264 depacketizer; MD5 for Digest auth |
| `src/audio.ts` | G.711 (A-law / mu-law) decode and Web Audio playback of the live sound |
| `src/ports.ts` | groups the open ports by the add-on or process that opened them (same file as the XM page's) |
| `src/onvif.ts`, `src/sha1.ts` | ONVIF reader (HTTP over the bridge, WS-Security digest); SHA-1 in plain JS |
| `src/video.ts` | the streams' video settings from ONVIF and the config, and the `3418` body |
| `src/codec.ts`, `src/mp4.ts`, `src/sinks.ts` | from cam-web: Annex B helpers, codec strings, SPS size, fMP4 muxer, players |
| `src/state.ts` | the one source of truth (`auth`) and the command connection derived from it |
| `src/digital-ptz.ts` | gesture zoom/pan (from cam-web) |
| `src/Live.tsx`, `Ptz.tsx`, `Lens.tsx`, `Settings.tsx`, `Login.tsx`, `ui.tsx`, `main.tsx`, `style.css` | the app |
| `bridge/carecam_ws.c`, `bridge/start.s` | the bridge, page server, `GET /addons`, `GET /ports` and `GET/PUT /addon/NAME` for the camera (freestanding, see below) |
| `build.sh` | builds `dist/index.html` and `dist/carecam_ws` |
| `dev-bridge.js` | the same bridge for development, on the computer (to the camera over the LAN) |

## Build

```sh
./build.sh        # -> dist/index.html (one self-contained file, about 80 KB) and dist/carecam_ws (about 5 KB)
```

Needs bun and an ARM cross compiler (`arm-linux-musleabihf-gcc` from Homebrew; only the compiler and libgcc are
used).

Development, without touching the camera:

```sh
CAM=CAMERA_IP bun dev-bridge.js              # bridge on :8082 -> the camera's 16668, 8554 and 6688 over the LAN
bun run dev                                  # then http://localhost:5173/?ws=localhost:8082
# or the built page: http://localhost:8082/?ws=localhost:8082
```

`?ws=HOST:PORT` points the page at a bridge on another host; by default it uses the page's own host and port.

## Install on the camera

It is the [`web-page-on-port-80`](../addons/web-page-on-port-80/) add-on:

```sh
python3 addons/install.py CAMERA_IP install web-page-on-port-80
```

The files go to `/app/userdata` (jffs2, writable, persists; `/app` itself is read-only squashfs):
`carecam_ws`, `index.html`, and the boot step `boot.d/web-page-on-port-80.sh`, which starts
`carecam_ws 80 index.html` at boot ([`start-mods-at-boot`](../addons/start-mods-at-boot/)). Edit the boot
step to change the port. Then open `http://CAMERA_IP/`.

To restart the bridge by hand, stop it by its exact name and start the boot step again:

```sh
killall carecam_ws; (/app/userdata/boot.d/web-page-on-port-80.sh &)
```

Never touch the `apollo` process (it holds `/dev/watchdog`: killing it reboots the camera).

## The musl / ARMv6 lesson

The FH8626V100 is a real ARMv6 (ARM1176-class): VFP, but no NEON and no `dmb`. Two traps with Homebrew's
`arm-linux-musleabihf-gcc`:

1. Any musl binary dies with SIGILL before `main`: musl decides between its ARMv6 and ARMv7 atomics at run time,
   assumes ARMv7 when the CPU has the TLS register, and only downgrades by reading `v6l` from `AT_PLATFORM`, which
   this vendor kernel does not provide. The first lock inside `__libc_start_main` runs a `dmb`. Even a static
   `printf("hi\n")` crashes. So `carecam_ws` is fully freestanding: its own `_start` (`start.s`), raw `svc #0`
   syscalls, no libc at all.
2. The toolchain defaults to `-mfpu=neon-vfpv4`, so even freestanding code can get NEON instructions: a
   struct-array compound literal at `-Os` became NEON stores and died with SIGILL. `build.sh` passes
   `-march=armv6 -mfpu=vfp`, and `wsframe()` fills its iovecs field by field.

## Tested

2026-12-10, Chrome on a Mac, through `dev-bridge.js` (the page and the protocols exactly as on the camera, only the
bridge runs on the computer): login with the token; Image and Device tabs show the camera's real values; video
plays with WebCodecs (H.264 1280x720, 12.5 fps, about 450 kbit/s, lag 0 ms) and with MSE (`?mse`: lag 100-250 ms);
the joystick turns the camera right and back left and stops on release; the page reconnects after another client's
login ended its ZJ session.

Then again on a plain-http page that is not localhost (the dev bridge on the computer's LAN address: no secure context,
no `crypto.subtle`, no `VideoDecoder`, as on the camera's own page or a phone): login with the pure-JS AES, the
settings read back, video through MSE (1280x720, 12.5 fps, lag 150-240 ms). `aes.ts` was checked against
Node's AES-128-CBC on 300 random keys, IVs and lengths.

The step joystick, the same way, with `?nohalt` (no stop sent at all, the lost-stop case): held 1.5 to 4.5 s in
each direction, the picture moved continuously (an image-difference meter on the video, every 100 ms) and stopped
by itself 0.1 to 1.8 s after release, counted on the picture (about 0.7 s of that is the camera's reaction and
video delay); no run-on, no spin.

2026-12-11, on the camera itself as the [`web-page-on-port-80`](../addons/web-page-on-port-80/) add-on: the page
served on port 80, and the speaker volume set from it (see
[`speaker-volume-works`](../addons/speaker-volume-works/README.md#tested)).

Not tried yet: presets, cruises, self-check, sounds, set time, reboot, hidden-tab stop, a phone.
