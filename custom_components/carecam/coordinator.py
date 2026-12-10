"""Polls the CareCam's status and config; every entity state is derived from it."""

from __future__ import annotations

from datetime import timedelta
import logging
from typing import Any

from homeassistant.helpers.update_coordinator import DataUpdateCoordinator, UpdateFailed

from . import stream
from .onvif import OnvifReader
from .protocol import CareCamError, CareCamSession

_LOGGER = logging.getLogger(__name__)

# read-only queries that work on the local connection
M_NETWORK = "3472"
M_TFCARD = "344e"
M_TIME = "343e"  # camera zone and local time
# Config sync. Live, the camera ignores ConfType and always returns every block:
# Device, Camera, PresetSetting (presets), InAIIoT (built-in functions +
# abilities) and System (keys: not kept). Timer policies are not included.
M_CONFIG = "331c"
CONF_CAMERA = 2


def find_key(obj: Any, key: str) -> Any:
    """First value stored under `key` anywhere in a reply."""
    if isinstance(obj, dict):
        if key in obj:
            return obj[key]
        children = obj.values()
    elif isinstance(obj, list):
        children = obj
    else:
        return None
    for child in children:
        found = find_key(child, key)
        if found is not None:
            return found
    return None


class CareCamCoordinator(DataUpdateCoordinator[dict[str, Any]]):
    """Reads status and the camera config (for real entity states)."""

    def __init__(self, hass, session: CareCamSession, onvif: OnvifReader | None = None) -> None:
        super().__init__(
            hass, _LOGGER, name="carecam", update_interval=timedelta(minutes=2)
        )
        self._session = session
        self._onvif = onvif

    async def _read_config(self) -> dict[str, Any]:
        return await self._session.send(
            M_CONFIG, {"Items": [{"ConfType": CONF_CAMERA, "Sign": 0}]}
        )

    async def _encoders(self) -> list | None:
        return await self._onvif.encoders() if self._onvif else None

    async def read_streams(self) -> dict[int, dict]:
        """Both sources read now (stream.merge): used to check a video setting took."""
        cfg = await self._read_config()
        return stream.merge((cfg.get("Camera") or {}).get("Streamers"), await self._encoders())

    async def _async_update_data(self) -> dict[str, Any]:
        data: dict[str, Any] = {}
        try:
            data["network"] = await self._session.send(M_NETWORK)
            data["tfcard"] = await self._session.send(M_TFCARD)
            cfg = await self._read_config()
        except CareCamError as err:
            raise UpdateFailed(str(err)) from err
        data["camera"] = cfg.get("Camera", {})
        # each stream's video settings: ONVIF where it answers, else the config alone
        data["streams"] = stream.merge(data["camera"].get("Streamers"), await self._encoders())
        data["device"] = cfg.get("Device", {})
        data["ptz"] = cfg.get("PresetSetting", {})
        data["in_iot"] = cfg.get("InAIIoT", {})
        return data
