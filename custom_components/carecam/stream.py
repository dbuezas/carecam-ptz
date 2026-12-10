"""Video settings of each stream (main, sub, low), all set with 3418 (SetPeerVideoParam).

Two sources, the same rules as the web app's webapp/src/video.ts:
- ONVIF (onvif.py): resolution, frame rate, bitrate cap, keyframe interval. What the
  encoders really do, for all three streams. The camera's config (331C) does not follow
  the sub stream's frame rate and has no "Low" stream at all (checked live).
- the config (331C Streamers): rate control, smart encoding, codec, and the choices
  (ResolutionAbility, VideoEncAbility); also everything else when ONVIF is off.

Every set goes through apply(): it sends the whole stream body, then reads both sources
again. The firmware answers CODE 0 even to values it does not support and keeps its own
(e.g. EncType 5 on an H.264-only model), so the read-back is the only way to know. A
value that did not stick raises, and the entity shows what the camera really has.
"""

from __future__ import annotations

from collections.abc import Awaitable, Callable
from dataclasses import dataclass

from .protocol import M_SET_VIDEO_PARAM, RESOLUTIONS, CareCamError, CareCamSession

# bitrate level -> cap in kbit/s (ONVIF BitrateLimit), measured live: one table for every
# stream, each clamps it to its own range (main 720p: 256-4096, 360p: 96-2048); 14 and up
# are rejected (CODE -1)
BITRATE_KBPS = {
    1: 96, 2: 128, 3: 196, 4: 256, 5: 384, 6: 512, 7: 768,
    8: 1024, 9: 1536, 10: 2048, 11: 2560, 12: 3072, 13: 4096,
}
_LEVEL_BY_KBPS = {k: lvl for lvl, k in BITRATE_KBPS.items()}
# EncType codes; VideoEncAbility is a bitmask of them (2 = H.264 only).
CODECS = {"H.264": 2, "H.265": 4}
_CODEC_BY_NAME = {"H264": 2, "H265": 4}
RATE_CONTROL = {"CBR": 0, "VBR": 1}  # measured: 0 fills the cap, 1 only uses what the picture needs
_RES_BY_HEIGHT = {240: 4096, 360: 1, 368: 1, 480: 2, 720: 4, 960: 8, 1080: 16, 1088: 16, 1200: 32, 1440: 2048, 2160: 512}
STREAM_NAMES = {0: "Main", 1: "Sub", 2: "Low"}


@dataclass(frozen=True)
class Field:
    key: str  # entity key and translation key
    read: str  # name in the config's Streamers entry
    write: str  # name in the 3418 body


RESOLUTION = Field("resolution", "Resolution", "Resolution")
CODEC = Field("codec", "EncType", "EncType")
FRAME_RATE = Field("frame_rate", "FrameRate", "FrameRate")
BITRATE = Field("bitrate", "BiteRate", "BitRate")  # sic: read and write spellings differ
KEYFRAME = Field("keyframe_interval", "FrameInterval", "FrameInterval")
RATE = Field("rate_control", "RateType", "RateType")
SMART = Field("smart_encoding", "SmartEncFlag", "SmartEncFlag")
FIELDS = (RESOLUTION, CODEC, FRAME_RATE, BITRATE, KEYFRAME, RATE, SMART)


class CareCamUnsupported(CareCamError):
    """The camera accepted the command but kept its old value."""


def _int(v: object) -> int | None:
    try:
        return int(v)  # type: ignore[arg-type]
    except (TypeError, ValueError):
        return None


def merge(streamers: list | None, encoders: list | None) -> dict[int, dict]:
    """{stream id: {"raw": config entry, "src": {key: "onvif"|"config"}, key: value}}."""
    by_id = {
        _int(s.get("StreamID")): s for s in streamers or [] if isinstance(s, dict)
    }
    ids = {i for i in by_id if i is not None} | set(range(len(encoders or [])))
    out: dict[int, dict] = {}
    for sid in sorted(ids):
        raw = by_id.get(sid, {})
        s: dict = {"id": sid, "raw": raw, "src": {}}

        def put(key: str, value: int | None, src: str) -> None:
            if value is not None:
                s[key], s["src"][key] = value, src

        for f in FIELDS:
            put(f.key, _int(raw.get(f.read)), "config")
        e = encoders[sid] if encoders and sid < len(encoders) else None
        if e:
            put(RESOLUTION.key, _RES_BY_HEIGHT.get(e.get("h")), "onvif")
            put(FRAME_RATE.key, e.get("fps") or None, "onvif")
            put(BITRATE.key, _LEVEL_BY_KBPS.get(e.get("kbps")), "onvif")
            put(KEYFRAME.key, e.get("gop") or None, "onvif")
            if CODEC.key not in s:
                put(CODEC.key, _CODEC_BY_NAME.get(e.get("codec")), "onvif")
        if s["src"].get(BITRATE.key) == "config":  # main's levels 1-4 are one cap (no ONVIF to tell)
            s[BITRATE.key] = max(s[BITRATE.key], 4)
        if raw or FRAME_RATE.key in s:
            out[sid] = s
    return out


def checkable(stream: dict, key: str) -> bool:
    """Whether a changed value can be checked after a set: anything read from ONVIF, and
    the config's values except the sub streams' frame rate (the config keeps the old one)."""
    return stream["src"].get(key) == "onvif" or stream["id"] == 0 or key != FRAME_RATE.key


def body(stream: dict, **changes: int) -> dict:
    """The 3418 body: the stream's current values with `changes` on top. Fields the
    config does not give (the Low stream) get the camera's usual values."""
    v = {**stream, **changes}
    raw = stream["raw"]
    smart = v.get(SMART.key)
    return {
        "StreamID": str(stream["id"]),
        "Resolution": str(v.get(RESOLUTION.key)),
        "EncType": str(v.get(CODEC.key, 2)),
        "SmartEncFlag": str(raw.get("SmartEncFlag", 0) if smart is None else smart),
        "Quality": str(raw.get("Quality", 2)),
        "FrameRate": str(v.get(FRAME_RATE.key)),
        "BitRate": str(v.get(BITRATE.key, raw.get("BiteRate"))),
        "RateType": str(v.get(RATE.key, raw.get("RateType", 1))),
        "FrameInterval": str(v.get(KEYFRAME.key)),
        "CamID": "0",
    }


def bit_options(mask: object, names: dict[str, int]) -> list[str]:
    """The names whose code is set in an ability bitmask."""
    m = _int(mask)
    return [n for n, code in names.items() if m and m & code]


def resolution_options(stream: dict) -> list[str]:
    return bit_options(stream["raw"].get("ResolutionAbility"), RESOLUTIONS)


def codec_options(stream: dict) -> list[str]:
    return bit_options(stream["raw"].get("VideoEncAbility"), CODECS)


async def apply(
    session: CareCamSession,
    stream: dict,
    field: Field,
    value: int,
    read: Callable[[], Awaitable[dict[int, dict]]],
) -> None:
    """Set one value of one stream, then check the camera really took it.
    `read` reads both sources again (the coordinator's read_streams)."""
    if not stream:
        raise CareCamError("no stream config yet")
    await session.send(M_SET_VIDEO_PARAM, body(stream, **{field.key: value}))
    if not checkable(stream, field.key):
        return
    got = (await read()).get(stream["id"], {}).get(field.key)
    if got is not None and got != value:
        raise CareCamUnsupported(
            f"this camera does not support {field.key} = {value} (it kept {got})"
        )
