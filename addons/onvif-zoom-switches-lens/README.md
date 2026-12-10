# onvif-zoom-switches-lens

**What it improves:** on the dual-lens model, ONVIF zoom switches the lens. Zoom in = tele, zoom out =
wide. It works in Home Assistant's ONVIF integration, Frigate, NVRs: anything that sends ONVIF zoom to
the camera's normal ONVIF port (6688). Nothing else changes: same port, same discovery.

## How

apollo's ONVIF server announces PTZ zoom, and a `ContinuousMove` with zoom answers OK, but its zoom hook
(`0x8a914`) only calls an empty function. At boot, `apatch` ([`../shared/apatch`](../shared/apatch/))
rewrites the start of that hook **in the running apollo's memory** with 6 instructions: speed 0 does
nothing, speed > 0 calls `zj_switch_lense(1)` (tele), speed < 0 calls `zj_switch_lense(0)` (wide).
That is the function the app's lens command (ZJ `3450`) runs, so the app, the page and the camera all
agree on the lens. If that lens is already on, it does nothing.

Nothing on flash changes: after a reboot apollo is stock, and the boot step patches it again. apatch
checks every byte first; on another apollo version it refuses and changes nothing (see
`/tmp/zoomlens.log`).

Only `ContinuousMove` is covered (what Home Assistant's ONVIF and most NVRs send for zoom).
`RelativeMove` and `AbsoluteMove` zoom still do nothing.

## Install / remove

```sh
python3 addons/install.py CAMERA_IP install onvif-zoom-switches-lens
python3 addons/install.py CAMERA_IP remove onvif-zoom-switches-lens    # also reverts the patch right away
```

On the camera: `/app/userdata/apatch` and `/app/userdata/boot.d/onvif-zoom-switches-lens.sh`.

## Tested

On my unit, 2026-12-11 (apollo md5 `c4ecec977fe4bc0fe53c3a0a79a36eb0`, UPX-packed, in `/app/abin`): zoom
in, zoom in again (stays tele), zoom out, checked with snapshots; again after a reboot. apollo kept running.
