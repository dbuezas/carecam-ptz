# Original flash dumps (local only — not committed)

These are the seven raw MTD partitions read from my own camera
(YGT AJL33PQ0866, firmware `YGT.AJL33PQ0866-v230511.1400`, SoC Fullhan FH8626V100).
Together they are the complete firmware image.

**They are deliberately git-ignored and never published.** See the reasons below.

| File | MTD | Size | Type | Contents |
|------|-----|------|------|----------|
| `mtd0_bootstrap.bin` | mtd0 | 64 KiB | raw | SoC bootstrap |
| `mtd1_ubootenv.bin`  | mtd1 | 64 KiB | raw | U-Boot environment |
| `mtd2_uboot.bin`     | mtd2 | 192 KiB | raw | U-Boot |
| `mtd3_kernel.bin`    | mtd3 | 3 MiB | uImage | Linux 4.9.129 kernel |
| `mtd4_data.bin`      | mtd4 | 512 KiB | JFFS2 (rw) | **device config + my Wi-Fi password + keys** |
| `mtd5_res.bin`       | mtd5 | 512 KiB | JFFS2 (rw) | resources: audio prompts (`welcome.wav`, …) |
| `mtd6_app.bin`       | mtd6 | ~3.7 MiB | SquashFS (ro) | `/app`: vendor binaries incl. the **private TLS key** |

## MD5

```
620feb9cbb02a4d90fd6168a1ab142bc  mtd0_bootstrap.bin
60728b4c782b5b139fb4df3a0d1fec33  mtd1_ubootenv.bin
82d8d32d28fcd05270c37d7c37ec16d1  mtd2_uboot.bin
1182863ae8cd4ecf167a4da1ad4c30bf  mtd3_kernel.bin
83011eb90bd5079b08d8e644c838c6f4  mtd4_data.bin
c5b22a5dc48039750b9a8c85ed99b7e3  mtd5_res.bin
9278ff418705045b9283c067e06ac2ae  mtd6_app.bin
```

## Why these are not published

- `mtd4_data` holds my home Wi-Fi SSID and password, device identity keys and per-device config.
- `mtd6_app` holds the camera's private TLS key (`/app/abin/self.key`) and the vendor's
  proprietary binaries (redistributing them would be a copyright problem).
- Every image is per-device anyway, so it would only expose my secrets, not help anyone.

If you dump your own camera, keep your images private for the same reasons.

## How I read them

See [`../README.md`](../README.md). In short: the firmware exposes an unauthenticated
command channel on TCP 1300; I used it to run `tftp` on the camera and push each
`/dev/mtdblockN` to a TFTP server on my laptop. Nothing was written to the camera.

## Extracting

```sh
# vendor filesystem (read-only root):
unsquashfs -d app mtd6_app.bin
# writable config / resources:
jefferson mtd4_data.bin -d data     # or mount -t jffs2 via mtd/nandsim
binwalk -e mtd3_kernel.bin
```
