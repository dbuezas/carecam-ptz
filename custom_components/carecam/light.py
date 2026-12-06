"""White lamp (spotlight) of CareCam models that have one.

On = a camera timer that keeps the lamp lit for "White light duration" minutes,
like the app's 1/3/6/10-minute buttons. Off = that timer is deleted.

The camera does not report its timers back, so the end time of the last "on"
is the one source of truth for the state: on while now < on_until. It is
restored after a Home Assistant restart.
"""

from __future__ import annotations

from datetime import datetime, timedelta
from typing import Any

from homeassistant.components.light import ColorMode, LightEntity
from homeassistant.core import HomeAssistant, callback
from homeassistant.exceptions import HomeAssistantError
from homeassistant.helpers.entity_platform import AddConfigEntryEntitiesCallback
from homeassistant.helpers.event import async_track_point_in_time
from homeassistant.helpers.restore_state import RestoreEntity
from homeassistant.util import dt as dt_util

from . import CareCamConfigEntry
from .entity import device_info
from .inner import ability, lamp_off, lamp_on
from .protocol import CareCamError


async def async_setup_entry(
    hass: HomeAssistant,
    entry: CareCamConfigEntry,
    async_add_entities: AddConfigEntryEntitiesCallback,
) -> None:
    # unknown (block not read) still gets the entity; a clear "no" does not
    if ability(entry.runtime_data.coordinator.data, "LampAbility") is not False:
        async_add_entities([CareCamWhiteLight(entry)])


class CareCamWhiteLight(LightEntity, RestoreEntity):
    _attr_has_entity_name = True
    _attr_translation_key = "white_light"
    _attr_name = "White light"
    _attr_icon = "mdi:spotlight-beam"
    _attr_color_mode = ColorMode.ONOFF
    _attr_supported_color_modes = {ColorMode.ONOFF}

    def __init__(self, entry: CareCamConfigEntry) -> None:
        self._entry = entry
        self._attr_unique_id = f"{entry.unique_id}_white_light"
        self._attr_device_info = device_info(entry)
        self._on_until: datetime | None = None
        self._unsub_end = None

    @property
    def is_on(self) -> bool:
        return self._on_until is not None and dt_util.utcnow() < self._on_until

    @property
    def extra_state_attributes(self) -> dict[str, Any]:
        return {"on_until": self._on_until.isoformat() if self.is_on else None}

    @callback
    def _set_until(self, until: datetime | None) -> None:
        """Change the one stored truth, and redraw when the timer runs out."""
        if self._unsub_end:
            self._unsub_end()
            self._unsub_end = None
        self._on_until = until
        if until is not None and until > dt_util.utcnow():
            self._unsub_end = async_track_point_in_time(
                self.hass, self._timer_done, until
            )
        self.async_write_ha_state()

    @callback
    def _timer_done(self, _now: datetime) -> None:
        # @callback: runs in the event loop (a plain lambda would run in a thread)
        self._unsub_end = None
        self._set_until(None)

    async def async_added_to_hass(self) -> None:
        await super().async_added_to_hass()
        last = await self.async_get_last_state()
        until = dt_util.parse_datetime(
            (last.attributes.get("on_until") or "") if last else ""
        )
        if until is not None and until > dt_util.utcnow():
            self._set_until(until)

    async def async_will_remove_from_hass(self) -> None:
        if self._unsub_end:
            self._unsub_end()

    async def async_turn_on(self, **kwargs: Any) -> None:
        minutes = int(self._entry.runtime_data.session.light_minutes)
        try:
            await lamp_on(self._entry.runtime_data.session, minutes)
        except CareCamError as err:
            raise HomeAssistantError(f"white light failed: {err}") from err
        self._set_until(dt_util.utcnow() + timedelta(minutes=minutes))
        # night vision was set to Auto, like the app does: show that too
        await self._entry.runtime_data.coordinator.async_refresh()

    async def async_turn_off(self, **kwargs: Any) -> None:
        try:
            await lamp_off(self._entry.runtime_data.session)
        except CareCamError as err:
            raise HomeAssistantError(f"white light failed: {err}") from err
        self._set_until(None)
