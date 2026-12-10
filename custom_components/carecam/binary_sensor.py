"""PTZ "moving" sensor for CareCam."""

from __future__ import annotations

from datetime import timedelta

from homeassistant.components.binary_sensor import (
    BinarySensorDeviceClass,
    BinarySensorEntity,
)
from homeassistant.const import EntityCategory
from homeassistant.core import HomeAssistant
from homeassistant.helpers.entity_platform import AddConfigEntryEntitiesCallback

from . import CareCamConfigEntry
from .entity import device_info
from .protocol import M_PTZ_STATUS, CareCamError


# Its own poll: the config poll (2 min) is far too slow to see a move.
SCAN_INTERVAL = timedelta(seconds=15)


async def async_setup_entry(
    hass: HomeAssistant,
    entry: CareCamConfigEntry,
    async_add_entities: AddConfigEntryEntitiesCallback,
) -> None:
    async_add_entities([CareCamPtzMoving(entry)], update_before_add=True)


class CareCamPtzMoving(BinarySensorEntity):
    """On while pan/tilt is moving (a cruise, a self-check, or a move command).

    The camera has no position encoder: this is the only PTZ state it reports."""

    _attr_has_entity_name = True
    _attr_translation_key = "ptz_moving"
    _attr_name = "PTZ moving"
    _attr_device_class = BinarySensorDeviceClass.MOVING
    _attr_entity_category = EntityCategory.DIAGNOSTIC
    _attr_should_poll = True

    def __init__(self, entry: CareCamConfigEntry) -> None:
        self._entry = entry
        self._attr_unique_id = f"{entry.unique_id}_ptz_moving"
        self._attr_device_info = device_info(entry)

    async def async_update(self) -> None:
        try:
            body = await self._entry.runtime_data.session.send(M_PTZ_STATUS, {})
        except CareCamError:
            self._attr_available = False
            return
        self._attr_available = True
        self._attr_is_on = str(body.get("Status")) == "1"
