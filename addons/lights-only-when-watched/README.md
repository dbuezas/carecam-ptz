# lights-only-when-watched

**What it improves:** at night the camera keeps its infrared LEDs off while no one watches the video and nothing is
recorded to the SD card. When someone opens the video, they come on within 0.1 s.

The camera still decides day or night by itself. This add-on only keeps the lights off in between. It is the same
program as on my XM cameras (the [icsee-ptz](https://github.com/dbuezas/icsee-ptz) repo,
`fw-addons/shared/lights-only-when-watched`), with this camera's pins.

## Use

```sh
python3 addons/install.py CAMERA_IP install lights-only-when-watched
```

It is on once installed. With [`web-page-on-port-80`](../web-page-on-port-80/), the web page (Device tab) and Home
Assistant show a *Lights only when watched* switch. Or edit `/app/userdata/lights-only-when-watched.conf` over
telnet. The program reads it every second, so a change needs no restart.

| Key | Default | Meaning |
|---|---|---|
| `enabled` | on | `enabled=0` turns the add-on off: the lights work as stock. Any other value, or no file, is on. |
| `idle_s` | `3` | The lights stay as stock for this many seconds after the last sign of watching, so a stream that stalls for a moment does not turn them off. |
| `pins` | the board's | The light pins, comma-separated (e.g. `pins=25`). By default they come from the camera's own board file, `/app/abin/board.cfg` (`gpio_infrared`). |

For the first 60 s after boot the lights work as stock.

To remove it: `python3 addons/install.py CAMERA_IP remove lights-only-when-watched`. The program gives the pin back
to the camera before it stops.

## How "watched" is decided

Every 100 ms the program counts the IP packets the camera itself sent (`/proc/net/snmp`, loopback left out). Video
is at least one packet a frame, 30 to 100 a second. With no viewer the camera sends 1 to 3 a second, 12 at most
(Home Assistant's polls, time sync). So 25 or more packets in the last second means someone watches. Every way of
watching counts: RTSP, the web page, the phone app, Home Assistant's camera view.

Sectors written to an SD card (`/proc/diskstats`) also count, so a recording at night has its lights.

Clients of [`wifi-repeater`](../wifi-repeater/) do not count: their packets are forwarded, not sent by the camera.

## The light pins panel

With `web-page-on-port-80`, the Device tab also shows a *Light pins* panel. It sets the infrared LEDs on or off,
and moves the IR-cut filter in (day) or out (night), by hand, whatever the day/night mode. The camera changes them
again at its next day/night switch or mode change. While no one watches, the add-on keeps the infrared off.

The panel talks to the program through a file in RAM, `/var/run/light-pins` (the bridge's `/addon/light-pins`). This
camera has no white LED.

## How it works

The program never writes a light's on/off value. It only takes the light's pin away from the camera's main program
(`apollo`): the pin becomes an input, so the light goes off. To give it back, the pin becomes an output again, with
the value `apollo` last wrote. So `apollo` stays the one source of truth for day and night.

The IR-cut filter is not touched, except from the panel: the image keeps its night look while the lights are off.

## Files

- `/app/userdata/lightsd`: the program.
- `/app/userdata/boot.d/lights-only-when-watched.sh`: starts it at boot.
- `/app/userdata/lights-only-when-watched.conf`: the settings (not created at install: no file means on).
- `/var/run/lightsd.log`: the output pins that changed level and kept it 2 s or more. Cover the lens at night to see
  the light pins of a new board come on.
