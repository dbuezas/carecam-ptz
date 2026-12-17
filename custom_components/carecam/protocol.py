"""Local (no-cloud) client for CareCam / Huiyun / YGTek (ZJ-TRAS) cameras.

Protocol reverse-engineered and confirmed live:
- TCP 16668. 8-byte header: 23 24 | METHOD_hi METHOD_lo | body length (big-endian)
  | EncType (0x30 plaintext / 0x31 AES) | 00.
- Login (METHOD 3114) is sent plaintext and carries UserToken = the device OwnerToken.
  The camera validates it locally; no cloud is used. The 3115 reply returns a session
  AES key/iv used for every later message. AES-128-CBC, PKCS#7, key = iv = first 16
  bytes of the login EncKey (we use the first 16 bytes of the OwnerToken to bootstrap).
"""

from __future__ import annotations

import asyncio
import json
import logging
import struct

from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

_LOGGER = logging.getLogger(__name__)

PORT = 16668

# METHOD codes (from libbusiness.so; the 0x34xx JSON family, confirmed live)
M_LOGIN = "3114"
M_PTZ = "3428"
M_PTZ_STATUS = "34c4"  # GetPeerPtzStatus: BODY {"Status": "1"} while the motors run
M_LENS = "3450"
M_SET_VIDEO_PARAM = "3418"  # Cmd_SetPeerVideoParam: resolution/fps/bitrate for a stream

# Resolution codes from CameraResolutionAbility (app enum); ResolutionAbility on each
# Streamer is a bitmask of the codes that model supports.
RESOLUTIONS = {
    "240p": 4096,
    "360p": 1,
    "480p": 2,
    "720p": 4,
    "960p": 8,
    "1080p": 16,
    "1200p": 32,
    "300w": 64,
    "400w": 128,
    "500w": 256,
    "4k": 512,
    "8k": 1024,
    "1440p": 2048,
}


# Directions for PTZ BODY "PTZControl" (strings); "0" stops.
# Step is the distance a move travels (Step 360 = a full turn), and a move with a
# small Step self-completes on its own. "Keep turning until a stop" (Step 360 +
# a later stop) is fragile: a lost/late stop runs the camera a full circle. So a
# held move is driven as a loop of small self-completing steps instead (see move()).
CONT_STEP = "15"  # per step of a held move; ~0.45s of motion, so a lost stop barely drifts
# A held move with a chosen Step (the speed bands of a joystick, as in the web app) is resent on a timer instead.
# Measured live (2026-12-10): one pan step runs about 0.05 + 0.3 * sqrt(Step) s, a tilt step about a third of
# that, and a new step sent while one runs replaces it. So the next one goes out at RESEND of that: continuous
# motion, and after a release the camera stops within one step.
STEP_MIN, STEP_MAX = 1, 20  # 20: a 1.4 s pan step, faster than CONT_STEP; bigger runs on too long after a release
RESEND = 0.6
MIN_GAP = 0.12  # s: never faster than this (each command waits for its reply anyway)


def step_seconds(direction: str, step: int) -> float:
    """How long one self-completing step runs (s); tilt (up/down) steps are about a third of a pan step."""
    return (0.05 + 0.3 * step**0.5) * (0.35 if direction in ("1", "2") else 1)
MOVE_SPEED = "7"
PTZ_UP, PTZ_DOWN, PTZ_LEFT, PTZ_RIGHT, PTZ_STOP = "1", "2", "3", "4", "0"


class CareCamError(Exception):
    """Talking to the camera failed."""


class CareCamRejected(CareCamError):
    """The camera answered, but refused the command (CODE != 0)."""


def _pad(data: bytes) -> bytes:
    n = 16 - (len(data) % 16) or 16
    return data + bytes([n]) * n


def _unpad(data: bytes) -> bytes:
    return data[:-data[-1]] if data and 1 <= data[-1] <= 16 else data


class CareCamClient:
    """One short-lived session: connect, login, send a few commands, close."""

    def __init__(self, host: str, owner_token: str) -> None:
        self._host = host
        self._token = owner_token
        self._boot = owner_token[:16].encode()  # bootstrap AES key/iv
        self._key = self._boot
        self._iv = self._boot
        self._reader: asyncio.StreamReader | None = None
        self._writer: asyncio.StreamWriter | None = None

    async def __aenter__(self) -> "CareCamClient":
        await self._connect()
        await self._login()
        return self

    async def __aexit__(self, *exc: object) -> None:
        await self.close()

    async def _connect(self) -> None:
        try:
            self._reader, self._writer = await asyncio.wait_for(
                asyncio.open_connection(self._host, PORT), timeout=6
            )
        except (OSError, asyncio.TimeoutError) as err:
            raise CareCamError(f"connect failed: {err}") from err

    async def close(self) -> None:
        if self._writer is not None:
            self._writer.close()
            try:
                await self._writer.wait_closed()
            except OSError:
                pass
            self._writer = None

    def _frame(self, method: str, body: dict, plaintext: bool) -> bytes:
        payload = json.dumps({"METHOD": method, "SEQID": "1", "BODY": body}).encode()
        if plaintext:
            enc_type = 0x30
        else:
            payload = Cipher(
                algorithms.AES(self._key), modes.CBC(self._iv)
            ).encryptor().update(_pad(payload))
            enc_type = 0x31
        header = (
            b"\x23\x24"
            + bytes([int(method[:2], 16), int(method[2:], 16)])
            + struct.pack(">H", len(payload))
            + bytes([enc_type, 0])
        )
        return header + payload

    async def _read_msg(self) -> tuple[str, dict]:
        """Read one message; return (METHOD from the header, JSON body or {})."""
        assert self._reader is not None
        try:
            header = await asyncio.wait_for(self._reader.readexactly(8), timeout=6)
            length = struct.unpack(">H", header[4:6])[0]
            body = await asyncio.wait_for(
                self._reader.readexactly(length), timeout=6
            )
        except (asyncio.IncompleteReadError, asyncio.TimeoutError, OSError) as err:
            raise CareCamError(f"no reply: {err}") from err
        method = f"{header[2]:02X}{header[3]:02X}"
        if not body:
            return method, {}  # e.g. the 15 s heartbeat, METHOD 0000
        if header[6] == 0x31:
            for key, iv in ((self._key, self._iv), (self._boot, self._boot)):
                try:
                    plain = _unpad(
                        Cipher(algorithms.AES(key), modes.CBC(iv))
                        .decryptor()
                        .update(body)
                    )
                    if plain[:1] in (b"{", b"["):
                        body = plain
                        break
                except ValueError:
                    continue
        try:
            return method, json.loads(body.decode(errors="replace"))
        except ValueError as err:
            raise CareCamError("bad reply") from err

    async def _send(self, method: str, body: dict, plaintext: bool = False) -> dict:
        assert self._writer is not None
        self._writer.write(self._frame(method, body, plaintext))
        await self._writer.drain()
        # Skip heartbeats and anything else until the reply (request METHOD + 1)
        expected = f"{int(method, 16) + 1:04X}"
        for _ in range(20):
            got, reply = await self._read_msg()
            if got == expected:
                break
        else:
            raise CareCamError(f"no {expected} reply")
        if reply.get("CODE") not in (None, "0"):
            raise CareCamRejected(f"{method} rejected: CODE {reply.get('CODE')}")
        return reply

    async def _login(self) -> None:
        reply = await self._send(
            M_LOGIN,
            {
                "UserToken": self._token,
                "OsType": "1",
                "SDKVersion": "50663936",
                "EncType": "49",
                "EncKey": self._boot.decode(),
                "EncLoad": self._boot.decode(),
            },
            plaintext=True,
        )
        info = reply.get("BODY", {})
        if info.get("EncKey") and info.get("EncLoad"):
            self._key = info["EncKey"].encode()[:16]
            self._iv = info["EncLoad"].encode()[:16]

    # ---- public commands ---------------------------------------------------

    async def ptz(self, direction: str, seconds: float = 0.6) -> None:
        """Nudge: move in a direction, then stop."""
        await self._send(
            M_PTZ,
            {"PTZType": "0", "PTZControl": direction, "Step": CONT_STEP, "Speed": MOVE_SPEED},
        )
        await asyncio.sleep(seconds)
        await self._send(
            M_PTZ,
            {"PTZType": "0", "PTZControl": PTZ_STOP, "Step": "8", "Speed": "8"},
        )

    async def set_lens(self, lens_id: int) -> None:
        await self._send(M_LENS, {"LenID": str(lens_id)})


async def async_check(host: str, owner_token: str) -> None:
    """Validate host + token by logging in once. Raise CareCamError otherwise."""
    async with CareCamClient(host, owner_token):
        pass


class CareCamSession:
    """One shared, reused connection per camera; commands run one at a time.

    Overlapping short-lived logins made the camera answer the wrong session
    ("bad reply"), so every command goes through this single queue instead.
    """

    MAX_MOVE = 20.0  # seconds: a held move stops itself if the release never arrives

    def __init__(self, host: str, owner_token: str) -> None:
        self._host = host
        self._token = owner_token
        self._client: CareCamClient | None = None
        self._lock = asyncio.Lock()
        # the held move wanted now: (direction, Step or None for CONT_STEP), or None when released
        self._ptz_want: tuple[str, int | None] | None = None
        self._ptz_since = 0.0  # loop time of the last move() call: MAX_MOVE counts from the newest start
        self._ptz_task: asyncio.Task | None = None
        self.speed = "4"  # PTZ speed 1..8; set by the PTZ speed number entity
        self.step = "8"  # distance per tap-nudge (Step 360 = a full turn)
        self.light_minutes = 10  # white light "on" time; set by its number entity

    async def _run(self, action) -> None:
        # The camera drops about 1 in 5 logins at random, and any other login
        # (e.g. the phone app) breaks our session, so reconnect and retry.
        async with self._lock:
            for attempt in range(1, 4):
                try:
                    if self._client is None:
                        client = CareCamClient(self._host, self._token)
                        await client._connect()
                        await client._login()
                        self._client = client
                    await action(self._client)
                    return
                except CareCamRejected:
                    # One retry on a fresh session (the "no" may come from a stale
                    # one); a second "no" is the camera's real answer.
                    if attempt >= 2:
                        raise
                    await self._drop()
                    continue
                except CareCamError:
                    await self._drop()
                    if attempt == 3:
                        raise
                    await asyncio.sleep(0.3)

    async def _drop(self) -> None:
        if self._client is not None:
            await self._client.close()
            self._client = None

    async def _ptz_status(self) -> str | None:
        """34c4 -> "1" while the motors run, "0" when stopped (None on error)."""
        got: dict = {}

        async def act(c: CareCamClient) -> None:
            reply = await c._send(M_PTZ_STATUS, {})
            got["s"] = str(reply.get("BODY", {}).get("Status"))

        try:
            await self._run(act)
        except CareCamError:
            return None
        return got.get("s")

    async def _ptz_loop(self) -> None:
        """Drive a held move as a chain of small self-completing steps.

        Each step moves a short, known distance and stops on its own, so a
        dropped stop can never run the camera a full turn: releasing just clears
        _ptz_want and the loop stops sending. One wanted value, reconciled here:
        a new direction or Step is picked up at once.
        """
        loop = asyncio.get_running_loop()
        try:
            while self._ptz_want is not None and loop.time() - self._ptz_since < self.MAX_MOVE:
                want = self._ptz_want
                direction, step = want
                speed = self.speed
                sent = loop.time()
                await self._run(
                    lambda c: c._send(
                        M_PTZ,
                        {"PTZType": "0", "PTZControl": direction,
                         "Step": CONT_STEP if step is None else str(step), "Speed": speed},
                    )
                )
                if step is not None:
                    # chosen Step: resend before this step ends (timed, as in the web app),
                    # at once when the direction or Step changes, never when released
                    due = sent + max(MIN_GAP, step_seconds(direction, step) * RESEND)
                    while self._ptz_want == want and loop.time() < due:
                        await asyncio.sleep(min(0.05, max(0.0, due - loop.time())))
                    continue
                # wait for this step to self-complete (seen moving, then stopped),
                # but bail out at once when the direction changes or a stop arrives
                moved = False
                deadline = loop.time() + 2.0
                while self._ptz_want == want and loop.time() < deadline:
                    await asyncio.sleep(0.1)
                    st = await self._ptz_status()
                    if st == "1":
                        moved = True
                    elif st == "0" and moved:
                        break
        except CareCamError as err:  # nobody awaits this task: log here, or the error is lost
            _LOGGER.warning("PTZ move stopped: %s", err)
        finally:
            self._ptz_task = None

    async def move(self, direction: str, step: int | None = None) -> None:
        """Keep moving in `direction` until stop(). Driven as self-completing
        steps, so a lost stop drifts at most one small step, never a full turn.
        `step`: the ZJ Step of each move (bigger = faster); None = CONT_STEP,
        each step awaited until the motors stop. Calling again while a move is
        held changes its direction or Step at once."""
        self._ptz_want = (direction, step)
        self._ptz_since = asyncio.get_running_loop().time()
        if self._ptz_task is None or self._ptz_task.done():
            self._ptz_task = asyncio.get_running_loop().create_task(self._ptz_loop())

    async def stop(self) -> None:
        # Clear the wanted direction first: the loop stops sending on its own, so
        # this does not depend on the stop command below reaching the camera.
        self._ptz_want = None
        task = self._ptz_task
        if task is not None:
            await asyncio.gather(task, return_exceptions=True)
        await self._run(
            lambda c: c._send(
                M_PTZ,
                {"PTZType": "0", "PTZControl": PTZ_STOP, "Step": "8", "Speed": "8"},
            )
        )

    async def nudge(self, direction: str, seconds: float = 0) -> None:
        """One small step. Step (not time) sets the distance, so a single move
        command of a small Step self-completes — no continuous move + stop."""
        self._ptz_want = None  # a tap cancels any held move in progress
        step, speed = self.step, self.speed
        await self._run(
            lambda c: c._send(
                M_PTZ,
                {"PTZType": "0", "PTZControl": direction, "Step": step, "Speed": speed},
            )
        )

    async def set_lens(self, lens_id: int) -> None:
        await self._run(lambda c: c.set_lens(lens_id))

    async def fire(self, method: str, body: dict) -> None:
        """Send once without waiting for a reply.

        For commands the camera doesn't answer with METHOD+1 (34A4 play sound,
        34D0 OSD flag): waiting would time out and the retry would repeat them.
        """

        async def act(c: CareCamClient) -> None:
            c._writer.write(c._frame(method, body, False))
            await c._writer.drain()

        await self._run(act)

    async def play_sound(self, name: str) -> None:
        await self.fire("34a4", {"CtrlType": "1", "Name": name})

    async def play_audio(self, name: str, mulaw: bytes) -> None:
        """Upload a G.711 mu-law clip (8kHz mono) and play it on the speaker."""
        mulaw = mulaw + b"\xff" * 1600  # ~200ms trailing silence so the tail isn't clipped
        size = len(mulaw)

        async def upload(c: CareCamClient) -> None:
            # open the sound-file upload channel (frame 21 1A, reply 21 1B)
            await c._send("211A", {"ChannelID": 0, "SoundName": name, "FileSize": size})
            ctr = 0
            for off in range(0, size, 1024):
                chunk = mulaw[off : off + 1024]
                pkt = (
                    b"\x23\x24\x50\x12"
                    + struct.pack(">H", len(chunk) + 4)
                    + b"\x00\x00"
                    + struct.pack(">H", 0)  # channel id
                    + struct.pack(">H", ctr)  # block counter
                    + chunk
                )
                c._writer.write(pkt)
                ctr += 1
            await c._writer.drain()

        await self._run(upload)
        await self.play_sound(name)

    async def sound_list(self) -> list[str]:
        body = await self.send("34a0", {"SoundType": 0})
        return [
            s["Name"]
            for s in body.get("SoundList", [])
            if isinstance(s, dict) and s.get("Name")
        ]

    async def send(self, method: str, body: dict | None = None) -> dict:
        """Send any command; return the reply BODY. Used by config entities."""
        result: dict = {}

        async def act(c: CareCamClient) -> None:
            reply = await c._send(method, body or {})
            result["body"] = reply.get("BODY", {})

        await self._run(act)
        return result.get("body", {})

    async def close(self) -> None:
        self._ptz_want = None
        task = self._ptz_task
        if task is not None:
            await asyncio.gather(task, return_exceptions=True)
        async with self._lock:
            await self._drop()
