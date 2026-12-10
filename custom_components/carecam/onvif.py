"""ONVIF, only to READ the video encoders' real settings (see stream.py).

The camera's own config (331C) does not follow some changes: after a 3418 on the sub
stream its frame rate there stays the old one, and the third "Low" stream is not in it
at all (checked live). ONVIF's GetVideoEncoderConfigurations shows what the encoders
really do, for all three. Settings are still SET with 3418. Not every camera may have
ONVIF on: a failed read gives None, and the callers use the config alone.
"""

from __future__ import annotations

import base64
from datetime import UTC, datetime
import hashlib
import os
import re

import aiohttp

ONVIF_PORT = 6688  # the camera's ONVIF server (also in the README)


def _security(user: str, password: str) -> str:
    nonce = os.urandom(16)
    created = datetime.now(UTC).strftime("%Y-%m-%dT%H:%M:%SZ")
    digest = base64.b64encode(
        hashlib.sha1(nonce + created.encode() + password.encode()).digest()
    ).decode()
    return (
        '<s:Header><Security xmlns="http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-wssecurity-secext-1.0.xsd">'
        f"<UsernameToken><Username>{user}</Username>"
        '<Password Type="http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-username-token-profile-1.0#PasswordDigest">'
        f"{digest}</Password>"
        '<Nonce EncodingType="http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-soap-message-security-1.0#Base64Binary">'
        f"{base64.b64encode(nonce).decode()}</Nonce>"
        '<Created xmlns="http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-wssecurity-utility-1.0.xsd">'
        f"{created}</Created></UsernameToken></Security></s:Header>"
    )


def _tag(xml: str, name: str) -> str | None:
    m = re.search(rf"<(?:\w+:)?{name}>([^<]*)<", xml)
    return m.group(1) if m else None


def parse_encoders(xml: str) -> list[dict]:
    """GetVideoEncoderConfigurations reply -> [{w, h, fps, kbps, gop, codec}], by token."""
    out = []
    for m in re.finditer(
        r'<(?:\w+:)?Configurations\b[^>]*token="([^"]+)"[^>]*>(.*?)</(?:\w+:)?Configurations>',
        xml,
        re.S,
    ):
        x = m.group(2)

        def num(name: str) -> int | None:
            v = _tag(x, name)
            try:
                return int(float(v)) if v is not None else None
            except ValueError:
                return None

        out.append(
            {
                "token": m.group(1),
                "w": num("Width"),
                "h": num("Height"),
                "fps": num("FrameRateLimit"),
                "kbps": num("BitrateLimit"),
                "gop": num("GovLength"),
                "codec": _tag(x, "Encoding"),
            }
        )
    out.sort(key=lambda e: e["token"])
    return out


class OnvifReader:
    def __init__(self, http: aiohttp.ClientSession, host: str, user: str, password: str) -> None:
        self._http = http
        self._url = f"http://{host}:{ONVIF_PORT}/onvif/media_service"
        self._user = user
        self._password = password

    async def encoders(self) -> list[dict] | None:
        """The encoders in stream order, or None when ONVIF does not answer."""
        xml = (
            '<?xml version="1.0" encoding="UTF-8"?><s:Envelope xmlns:s="http://www.w3.org/2003/05/soap-envelope" '
            'xmlns:trt="http://www.onvif.org/ver10/media/wsdl">'
            f"{_security(self._user, self._password)}"
            "<s:Body><trt:GetVideoEncoderConfigurations/></s:Body></s:Envelope>"
        )
        try:
            async with self._http.post(
                self._url,
                data=xml,
                headers={"Content-Type": "application/soap+xml; charset=utf-8"},
                timeout=aiohttp.ClientTimeout(total=5),
            ) as r:
                if r.status != 200:
                    return None
                return parse_encoders(await r.text()) or None
        except (aiohttp.ClientError, TimeoutError):
            return None
