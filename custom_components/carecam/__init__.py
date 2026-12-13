"""CareCam local integration: RTSP video + PTZ + lens switch, no cloud."""

from __future__ import annotations

import asyncio
from dataclasses import dataclass, field

from homeassistant.config_entries import ConfigEntry
from homeassistant.const import CONF_HOST, Platform
from homeassistant.core import HomeAssistant
from homeassistant.helpers.aiohttp_client import async_get_clientsession

from .const import (
    CONF_OWNER_TOKEN,
    CONF_RTSP_PASS,
    CONF_RTSP_USER,
    DEFAULT_RTSP_PASS,
    DEFAULT_RTSP_USER,
)
from .coordinator import CareCamCoordinator
from .onvif import OnvifReader
from .protocol import CareCamSession
from .addon import ADDONS, AddonCoordinator

PLATFORMS = [
    Platform.BINARY_SENSOR,
    Platform.CAMERA,
    Platform.BUTTON,
    Platform.LIGHT,
    Platform.SELECT,
    Platform.NUMBER,
    Platform.SWITCH,
    Platform.SENSOR,
    Platform.MEDIA_PLAYER,
    Platform.TEXT,
]

type CareCamConfigEntry = ConfigEntry["CareCamData"]


@dataclass
class CareCamData:
    """Runtime data: one shared session per camera, plus a status coordinator."""

    session: CareCamSession
    coordinator: CareCamCoordinator
    # the add-ons with settings that the camera has, by name
    addons: dict[str, AddonCoordinator] = field(default_factory=dict)
    # an add-on found after setup has asked for a reload of the entry (one is enough)
    reload_scheduled: bool = False


async def async_setup_entry(hass: HomeAssistant, entry: CareCamConfigEntry) -> bool:
    session = CareCamSession(entry.data[CONF_HOST], entry.data[CONF_OWNER_TOKEN])
    onvif = OnvifReader(  # same login as RTSP: the camera has one user list for both
        async_get_clientsession(hass),
        entry.data[CONF_HOST],
        entry.data.get(CONF_RTSP_USER, DEFAULT_RTSP_USER),
        entry.data.get(CONF_RTSP_PASS, DEFAULT_RTSP_PASS),
    )
    coordinator = CareCamCoordinator(hass, session, onvif)
    entry.runtime_data = CareCamData(session=session, coordinator=coordinator)
    # first read may fail if the camera is briefly busy; entities still load
    await coordinator.async_config_entry_first_refresh()
    addons = [AddonCoordinator(hass, entry, name) for name in ADDONS]
    results = await asyncio.gather(*(addon.async_probe() for addon in addons))
    for name, addon, found in zip(ADDONS, addons, results):
        if found is None:  # the bridge did not answer clearly: ask again later
            entry.async_on_unload(addon.async_probe_later())
        if found:
            entry.runtime_data.addons[name] = addon
    await hass.config_entries.async_forward_entry_setups(entry, PLATFORMS)
    return True


async def async_unload_entry(hass: HomeAssistant, entry: CareCamConfigEntry) -> bool:
    unloaded = await hass.config_entries.async_unload_platforms(entry, PLATFORMS)
    if unloaded:
        await entry.runtime_data.session.close()
    return unloaded
