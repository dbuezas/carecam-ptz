# apatch: read and patch the running apollo, in RAM

`apollo` is the camera's main program. `apatch` works on it **in memory, while it runs**, through
`/proc/PID/mem`. Nothing on flash changes: after a reboot apollo is stock again. Used by
[`onvif-zoom-switches-lens`](../../onvif-zoom-switches-lens/) and
[`speaker-volume-works`](../../speaker-volume-works/).

Every patch lists the exact bytes it expects, plus "guard" bytes elsewhere it relies on (such as the
function it calls). If any differ (another apollo version, or apollo still unpacking), it writes nothing.

| Command | What it does |
|---|---|
| `apatch PID apply [NAME [N]]` | apply the patches (or only NAME). Patches: `zoomlens`, `savedvolume` (N = the volume to use before apollo loads the saved one) |
| `apatch PID revert [NAME]` | put the stock bytes back |
| `apatch PID check [NAME]` | say `patched` or `stock` |
| `apatch PID volume` | the speaker volume watcher of `speaker-volume-works` (runs until apollo stops or `/app/userdata/boot.sh` disappears) |
| `apatch PID peek ADDR [WORDS]` | print memory as hex words (read only, for debugging) |
| `apatch PID find LO HI VALUE` | addresses in [LO, HI) that hold VALUE (read only, for debugging) |

Exit codes: 0 done (or already), 1 `check` says stock, 2 refused (bytes differ), 3 error.

Freestanding ARMv6 (no libc, like `carecam_ws`: a normal musl binary dies with SIGILL on this camera).
`./build.sh` makes `out/apatch` (about 5 KB). Addresses are apollo's virtual addresses: its UPX stub
unpacks the code to `0x10000`, the same as in the unpacked file.
