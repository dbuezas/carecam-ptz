# Original flash dumps (redacted)

These are the seven raw MTD partitions read from my own camera
(YGT AJL33PQ0866, firmware `YGT.AJL33PQ0866-v230511.1400`, SoC Fullhan FH8626V100).
Together they are the complete firmware image.

**They are published after redacting my personal data** (see "Redactions" below).
A few bytes are blanked; everything else is byte-for-byte what was on the flash.

| File | MTD | Size | Type | Contents |
|------|-----|------|------|----------|
| `mtd0_bootstrap.bin` | mtd0 | 64 KiB | raw | SoC bootstrap |
| `mtd1_ubootenv.bin`  | mtd1 | 64 KiB | raw | U-Boot environment |
| `mtd2_uboot.bin`     | mtd2 | 192 KiB | raw | U-Boot |
| `mtd3_kernel.bin`    | mtd3 | 3 MiB | uImage | Linux 4.9.129 kernel |
| `mtd4_data.bin`      | mtd4 | 512 KiB | JFFS2 (rw) | **device config + my Wi-Fi password + keys** |
| `mtd5_res.bin`       | mtd5 | 512 KiB | JFFS2 (rw) | resources: audio prompts (`welcome.wav`, …) |
| `mtd6_app.bin`       | mtd6 | ~3.7 MiB | SquashFS (ro) | `/app`: vendor binaries incl. the **private TLS key** |

## MD5 (as published, after redaction)

```
620feb9cbb02a4d90fd6168a1ab142bc  mtd0_bootstrap.bin
2c05edd2af5ae46140e2942cc2b48dfe  mtd1_ubootenv.bin
82d8d32d28fcd05270c37d7c37ec16d1  mtd2_uboot.bin
17f7c7701bb6c5c664b74165b8dfc576  mtd3_kernel.bin
a6527bc3176ae36e1505e2ef90862326  mtd4_data.bin
c5b22a5dc48039750b9a8c85ed99b7e3  mtd5_res.bin
9278ff418705045b9283c067e06ac2ae  mtd6_app.bin
```

## Redactions

To publish these without leaking my own data, a few byte ranges were overwritten with `X`
(same length, so every offset is unchanged):

- `mtd4_data`: `WIFI_SSID=` and `WIFI_PSK=` values (my home Wi-Fi) → `XXXX…`.
- `mtd1_ubootenv` and `mtd3_kernel`: the device UID (`CTEI`, a per-camera serial) → `XXXX…`.

Nothing else is changed. These redactions break the JFFS2/uImage checksums of the touched
nodes, which is harmless for study (unsquashfs/jefferson/binwalk still work) but means you
should not reflash `mtd1`/`mtd3`/`mtd4` as-is.

`mtd6_app` still contains the camera's self-signed TLS key and the vendor's proprietary
binaries; those are per-device / generic vendor code and are left in deliberately.

If you dump your own camera, redact your own `WIFI_*` and `CTEI` before sharing.

## How I read them

See [`../README.md`](../README.md). In short: the firmware exposes an unauthenticated
command channel on TCP 1300; I used it to run `tftp` on the camera and push each
`/dev/mtdblockN` to a TFTP server on my laptop. Nothing was written to the camera (the
redactions above were applied afterwards, to these files, on my laptop).

## Extracting

```sh
# vendor filesystem (read-only root):
unsquashfs -d app mtd6_app.bin
# writable config / resources:
jefferson mtd4_data.bin -d data     # or mount -t jffs2 via mtd/nandsim
binwalk -e mtd3_kernel.bin
```
