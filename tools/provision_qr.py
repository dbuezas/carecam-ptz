#!/usr/bin/env python3
"""
provision_qr.py — Wi-Fi provisioning for CareCam / Hemeng (ZJ SDK) cameras via QR code.

The camera films a QR code with its own lens and parses a plaintext string:
    n=<SSID>&p=<PASSWORD>&f=<flag>&c=<country>
(field map confirmed in the vendor app ZJQRActivatorImpl.generateQRCode; parsed on
 the device by ZJ_ParseWifiQRCodeString — see firmware/PROVISIONING.md.)

Wi-Fi-only (no account bind) uses f=31 (CN) or f=33 (non-CN). Default is f=33.

Usage:
    python3 provision_qr.py "MyWiFi" "MyPassword"
    python3 provision_qr.py "MyWiFi" "MyPassword" --country US --out qr.png --show
    python3 provision_qr.py "MyWiFi" "MyPassword" --bind <ownerToken>   # also claims device (f=32)

Then: factory-reset the camera, wait for the "ready to configure / waiting to connect"
voice/LED, and hold the camera ~15-25 cm from the displayed QR until it beeps/says connected.

Deps: pip install "qrcode[pil]"   (Pillow). ASCII fallback works with no deps.
"""
import argparse
import sys


def build_payload(ssid: str, password: str, country: str, bind: str | None, cn: bool) -> str:
    # Mirrors ZJQRActivatorImpl.generateQRCode (jadx-out). No encoding/obfuscation: plaintext.
    if bind:
        f = "30" if cn else "32"
        return f"n={ssid}&p={password}&i={bind}&f={f}&c={country}"
    f = "31" if cn else "33"
    return f"n={ssid}&p={password}&f={f}&c={country}"


def main() -> int:
    ap = argparse.ArgumentParser(description="Generate a Wi-Fi provisioning QR for CareCam/Hemeng cameras.")
    ap.add_argument("ssid")
    ap.add_argument("password")
    ap.add_argument("--country", default="US", help="Country code sent as c= (default US)")
    ap.add_argument("--cn", action="store_true", help="Use CN region flag (f=30/31) instead of f=32/33")
    ap.add_argument("--bind", default=None, help="Owner token to ALSO claim the device (optional)")
    ap.add_argument("--out", default=None, help="Write QR PNG to this path")
    ap.add_argument("--show", action="store_true", help="Open the QR image after generating")
    ap.add_argument("--print-only", action="store_true", help="Just print the payload string, no QR")
    args = ap.parse_args()

    payload = build_payload(args.ssid, args.password, args.country, args.bind, args.cn)
    print("QR payload:", payload)
    if args.print_only:
        return 0

    try:
        import qrcode
    except ImportError:
        print("\n(qrcode not installed) ASCII QR via `qrencode -t ANSIUTF8` or install: "
              "pip install 'qrcode[pil]'", file=sys.stderr)
        try:
            import subprocess
            subprocess.run(["qrencode", "-t", "ANSIUTF8", payload], check=True)
        except Exception:
            print("Tip: run with --print-only and paste the string into any QR generator.", file=sys.stderr)
            return 1
        return 0

    qr = qrcode.QRCode(error_correction=qrcode.constants.ERROR_CORRECT_M, box_size=12, border=4)
    qr.add_data(payload)
    qr.make(fit=True)
    img = qr.make_image(fill_color="black", back_color="white")
    out = args.out or "carecam_wifi_qr.png"
    img.save(out)
    print("Saved:", out)
    # Also render to terminal for convenience.
    qr.print_ascii(invert=True)
    if args.show:
        try:
            img.show()
        except Exception:
            pass
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
