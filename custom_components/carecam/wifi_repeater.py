"""The wifi-repeater add-on (addons/wifi-repeater): its config, for a switch and its network's name and password.

The web-page-on-port-80 bridge serves the add-on's config file on port 80: GET /addon/wifi-repeater answers its
key=value lines; PUT with some key=value lines sets those keys and answers the whole new file. No login (the
camera has none). The add-on applies a change within 5 s.
"""

from __future__ import annotations

from datetime import datetime, timedelta
import logging

import aiohttp

from homeassistant.config_entries import ConfigEntry
from homeassistant.const import CONF_HOST
from homeassistant.core import CALLBACK_TYPE, HomeAssistant
from homeassistant.exceptions import HomeAssistantError
from homeassistant.helpers.aiohttp_client import async_get_clientsession
from homeassistant.helpers.device_registry import DeviceInfo
from homeassistant.helpers.event import async_call_later
from homeassistant.helpers.update_coordinator import (
    CoordinatorEntity,
    DataUpdateCoordinator,
    UpdateFailed,
)

from .const import DOMAIN

_LOGGER = logging.getLogger(__name__)

PATH = "/addon/wifi-repeater"
POLL_INTERVAL = timedelta(seconds=60)
PROBE_AGAIN = 300  # s, when the bridge did not answer clearly at setup
TIMEOUT = aiohttp.ClientTimeout(total=5)

KEY_ENABLED = "enabled"
KEY_SSID = "ssid"
KEY_PASS = "pass"


def parse_conf(text: str) -> dict[str, str]:
    """The key=value lines of the config file (other lines are skipped)."""
    conf = {}
    for line in text.splitlines():
        key, sep, value = line.partition("=")
        if sep and key:
            conf[key] = value
    return conf


def format_conf(changes: dict[str, str]) -> str:
    """The body of a PUT: one key=value line per change."""
    for key, value in changes.items():
        if "=" in key or any(c in key + value for c in "\r\n"):
            raise ValueError(f"invalid line for {key}")
    return "".join(f"{key}={value}\n" for key, value in changes.items())


def is_enabled(conf: dict[str, str]) -> bool:
    """A missing "enabled" key means enabled."""
    return conf.get(KEY_ENABLED, "1").strip() != "0"


class WifiRepeaterCoordinator(DataUpdateCoordinator[dict[str, str]]):
    """Polls the repeater config of one camera."""

    def __init__(self, hass: HomeAssistant, entry: ConfigEntry) -> None:
        super().__init__(
            hass,
            _LOGGER,
            config_entry=entry,
            name=f"{DOMAIN} {entry.title} Wi-Fi repeater",
            update_interval=POLL_INTERVAL,
        )
        self._url = f"http://{entry.data[CONF_HOST]}{PATH}"

    async def _request(self, method: str, body: str | None = None) -> tuple[int, str]:
        session = async_get_clientsession(self.hass)
        async with session.request(
            method,
            self._url,
            data=body.encode() if body is not None else None,
            timeout=TIMEOUT,
        ) as resp:
            text = await resp.text(errors="replace")
            if resp.status == 200 and resp.content_type != "text/plain":
                return 404, ""  # another web server
            return resp.status, text

    async def async_probe(self) -> bool | None:
        """Does the camera have the add-on? True (with the first data set) or False;
        None when the bridge did not answer clearly (busy, starting, timed out)."""
        try:
            status, text = await self._request("GET")
        except aiohttp.ClientConnectorError as err:
            _LOGGER.debug("%s: %s", self.name, err)
            # refused: nothing listens on port 80, so no bridge; else: unknown
            return False if isinstance(err.os_error, ConnectionRefusedError) else None
        except (aiohttp.ClientError, TimeoutError, OSError) as err:
            _LOGGER.debug("%s: %s", self.name, err)
            return None
        if status >= 500:
            return None
        if status != 200:
            return False
        self.async_set_updated_data(parse_conf(text))
        return True

    def async_probe_later(self) -> CALLBACK_TYPE:
        """Asks again every few minutes until the answer is clear; once the add-on is
        found, reloads the entry so its entities appear. Returns the cancel function."""
        cancel: CALLBACK_TYPE

        async def again(_now: datetime) -> None:
            nonlocal cancel
            found = await self.async_probe()
            if found is None:
                cancel = async_call_later(self.hass, PROBE_AGAIN, again)
            elif found:
                self.hass.config_entries.async_schedule_reload(
                    self.config_entry.entry_id
                )

        cancel = async_call_later(self.hass, PROBE_AGAIN, again)
        return lambda: cancel()

    async def _async_update_data(self) -> dict[str, str]:
        try:
            status, text = await self._request("GET")
        except (aiohttp.ClientError, TimeoutError, OSError) as err:
            raise UpdateFailed(f"cannot reach the camera: {err}") from err
        if status != 200:
            raise UpdateFailed(f"HTTP {status}")
        return parse_conf(text)

    async def async_write(self, changes: dict[str, str]) -> None:
        """Set some keys; the answer is the whole new file."""
        try:
            status, text = await self._request("PUT", format_conf(changes))
        except (aiohttp.ClientError, TimeoutError, OSError) as err:
            raise HomeAssistantError(f"cannot reach the camera: {err}") from err
        if status != 200:
            raise HomeAssistantError(f"the camera refused the change (HTTP {status})")
        self.async_set_updated_data(parse_conf(text))


class WifiRepeaterEntity(CoordinatorEntity[WifiRepeaterCoordinator]):
    """An entity of the repeater add-on, on the camera's device."""

    _attr_has_entity_name = True
    key: str

    def __init__(self, coordinator: WifiRepeaterCoordinator) -> None:
        super().__init__(coordinator)
        entry = coordinator.config_entry
        self._attr_unique_id = f"{entry.unique_id}_wifi_repeater_{self.key}"
        self._attr_device_info = DeviceInfo(
            identifiers={(DOMAIN, entry.unique_id or entry.entry_id)}
        )

    @property
    def available(self) -> bool:
        return super().available and self.coordinator.data is not None
