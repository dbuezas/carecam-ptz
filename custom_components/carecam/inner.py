"""Built-in ("inner IoT") functions and the white-lamp timer.

Decoded from the CareCam Pro app (2.9.48, libbusiness.so); see decode/PROTOCOL.md.

The app has no plain "lamp on" command. To light the white lamp for N minutes it
writes a timer policy that runs from the camera's "now" to "now + N min", with an
output on the built-in lamp (AIIoTType 1007, CtrlType 1). Deleting the policy
ends it. This module mirrors that. The camera does not report timers back in its
config (checked live), so the lamp's on-time is tracked by the light entity.
"""

from __future__ import annotations

from datetime import datetime, timedelta
from typing import Any

from homeassistant.util import dt as dt_util

from .coordinator import M_TIME, find_key
from .protocol import CareCamRejected, CareCamSession

# AIIoTTypeEnum
IOT_MOTION = 1000
IOT_LAMP = 1007  # white lamp / spotlight
IOT_STATUS_LAMP = 1008  # status LED

M_SET_INNER_OPEN = "3432"  # {AIIoTType, AIIoTID, OpenFlag} (PropType/PropID: NVR only)
M_TIMER_POLICY = "3436"  # SetCmd 1 = set, 2 = delete
M_IR_MODE = "342e"
IR_AUTO = 0

# DefaultPolicyIDEnum: the app's two "lamp on for N minutes" timers
# (two, because a window that crosses midnight is split into two days)
LAMP_POLICIES = (20, 21)
DAY = 86400


def _truthy(value: Any) -> bool | None:
    if value is None:
        return None
    return str(value).lower() in ("1", "true")


def ability(data: dict | None, key: str) -> bool | None:
    """An ability flag from the inner-IoT block, or None if it was not read."""
    return _truthy(find_key((data or {}).get("in_iot"), key))


def iot_open(data: dict | None, iot_type: int) -> bool | None:
    """OpenFlag of one built-in function, or None if unknown."""
    for item in find_key((data or {}).get("in_iot"), "IoTS") or []:
        if isinstance(item, dict) and str(item.get("AIIoTType")) == str(iot_type):
            return _truthy(item.get("OpenFlag"))
    return None


def inner_open_body(iot_type: int, on: bool) -> dict[str, Any]:
    return {
        "AIIoTType": str(iot_type),
        "AIIoTID": "0",
        "OpenFlag": "1" if on else "0",
    }


def camera_now(time_body: dict | None) -> datetime:
    """The camera's local wall-clock time; HA's local time if it can't be read."""
    raw = find_key(time_body or {}, "Time")
    if isinstance(raw, str):
        for fmt in ("%Y-%m-%d %H:%M:%S", "%Y-%m-%dT%H:%M:%S", "%Y%m%d%H%M%S"):
            try:
                return datetime.strptime(raw.strip(), fmt)
            except ValueError:
                continue
    return dt_util.now().replace(tzinfo=None)


def _policy(policy_id: int, day: datetime, start: int, end: int) -> dict[str, Any]:
    return {
        "SetCmd": "1",
        "OpenFlag": "1",
        "PolicyID": str(policy_id),
        "PolicyName": f"INNER_LAMP_{policy_id}",
        "Week": "127",
        "StartTime": str(start),
        "EndTime": str(end),
        "LoopType": "1",
        "Day": day.strftime("%Y-%m-%d"),
        "Action": [
            {"AIIoTType": str(IOT_LAMP), "AIIoTID": "0", "Output": {"CtrlType": "1"}}
        ],
    }


def lamp_policies(now: datetime, minutes: int) -> list[dict[str, Any]]:
    """Timer bodies that keep the lamp on from `now` for `minutes`."""
    start = now.hour * 3600 + now.minute * 60 + now.second
    end = start + minutes * 60
    if end <= DAY:
        return [_policy(LAMP_POLICIES[0], now, start, end)]
    return [
        _policy(LAMP_POLICIES[0], now, start, DAY),
        _policy(LAMP_POLICIES[1], now + timedelta(days=1), 0, end - DAY),
    ]


async def _delete_lamp_policies(session: CareCamSession) -> None:
    for pid in LAMP_POLICIES:
        try:
            await session.send(
                M_TIMER_POLICY, {"SetCmd": "2", "PolicyID": str(pid)}
            )
        except CareCamRejected:
            pass  # no such timer (live, the camera answers OK anyway)


async def lamp_on(session: CareCamSession, minutes: int) -> None:
    """Light the white lamp for `minutes`, the way the app does."""
    now = camera_now(await session.send(M_TIME))
    await _delete_lamp_policies(session)
    # the app sets night vision to Auto first, so the lamp is allowed to light
    await session.send(M_IR_MODE, {"IRRedMode": IR_AUTO})
    for body in lamp_policies(now, minutes):
        await session.send(M_TIMER_POLICY, body)


async def lamp_off(session: CareCamSession) -> None:
    await _delete_lamp_policies(session)
