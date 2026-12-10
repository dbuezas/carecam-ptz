"""Speaker volume for CareCam (state read back from the camera config)."""

from __future__ import annotations

from homeassistant.components.number import (
    NumberEntity,
    NumberMode,
    RestoreNumber,
)
from homeassistant.const import PERCENTAGE, EntityCategory, UnitOfTime
from homeassistant.core import HomeAssistant
from homeassistant.exceptions import HomeAssistantError
from homeassistant.helpers.entity_platform import AddConfigEntryEntitiesCallback
from homeassistant.helpers.update_coordinator import CoordinatorEntity

from . import CareCamConfigEntry
from .coordinator import CareCamCoordinator
from .entity import device_info
from .inner import ability
from . import stream
from .video_entity import StreamEntity, streams_with
from .protocol import CareCamError

M_SET_VOLUME = "34b0"


async def async_setup_entry(
    hass: HomeAssistant,
    entry: CareCamConfigEntry,
    async_add_entities: AddConfigEntryEntitiesCallback,
) -> None:
    coordinator = entry.runtime_data.coordinator
    entities: list[NumberEntity] = [
        CareCamVolume(coordinator, entry),
        CareCamPtzSpeed(entry),
        CareCamPtzStep(entry),
        *_stream_numbers(coordinator, entry),
    ]
    if ability(coordinator.data, "LampAbility") is not False:  # same rule as the light
        entities.append(CareCamLightMinutes(entry))
    async_add_entities(entities)


class CareCamLightMinutes(RestoreNumber):
    """How long "White light" on keeps the lamp lit (the app offers 1/3/6/10 min)."""

    _attr_has_entity_name = True
    _attr_translation_key = "white_light_duration"
    _attr_name = "White light duration"
    _attr_native_min_value = 1
    _attr_native_max_value = 720  # the camera's LightMaxTime is 43200 s
    _attr_native_step = 1
    _attr_native_unit_of_measurement = UnitOfTime.MINUTES
    _attr_mode = NumberMode.BOX
    _attr_icon = "mdi:timer-outline"
    _attr_entity_category = EntityCategory.CONFIG

    def __init__(self, entry: CareCamConfigEntry) -> None:
        self._entry = entry
        self._attr_unique_id = f"{entry.unique_id}_white_light_duration"
        self._attr_device_info = device_info(entry)
        self._attr_native_value = 10

    async def async_added_to_hass(self) -> None:
        await super().async_added_to_hass()
        last = await self.async_get_last_number_data()
        if last and last.native_value is not None:
            self._attr_native_value = last.native_value
        self._entry.runtime_data.session.light_minutes = int(self._attr_native_value)

    async def async_set_native_value(self, value: float) -> None:
        self._attr_native_value = value
        self._entry.runtime_data.session.light_minutes = int(value)
        self.async_write_ha_state()


class CareCamPtzStep(RestoreNumber):
    """How far each PTZ tap moves (Step; 360 = a full turn)."""

    _attr_has_entity_name = True
    _attr_translation_key = "ptz_step"
    _attr_name = "PTZ step"
    _attr_native_min_value = 1
    _attr_native_max_value = 64
    _attr_native_step = 1
    _attr_mode = NumberMode.SLIDER
    _attr_icon = "mdi:arrow-expand-horizontal"
    _attr_entity_category = EntityCategory.CONFIG

    def __init__(self, entry: CareCamConfigEntry) -> None:
        self._entry = entry
        self._attr_unique_id = f"{entry.unique_id}_ptz_step"
        self._attr_device_info = device_info(entry)
        self._attr_native_value = 8

    async def async_added_to_hass(self) -> None:
        await super().async_added_to_hass()
        last = await self.async_get_last_number_data()
        if last and last.native_value is not None:
            self._attr_native_value = last.native_value
        self._entry.runtime_data.session.step = str(int(self._attr_native_value))

    async def async_set_native_value(self, value: float) -> None:
        self._attr_native_value = value
        self._entry.runtime_data.session.step = str(int(value))
        self.async_write_ha_state()


class CareCamPtzSpeed(RestoreNumber):
    """How fast PTZ moves (1 slow .. 8 fast). Applied to the shared session."""

    _attr_has_entity_name = True
    _attr_translation_key = "ptz_speed"
    _attr_name = "PTZ speed"
    _attr_native_min_value = 1
    _attr_native_max_value = 8
    _attr_native_step = 1
    _attr_mode = NumberMode.SLIDER
    _attr_icon = "mdi:speedometer"
    _attr_entity_category = EntityCategory.CONFIG

    def __init__(self, entry: CareCamConfigEntry) -> None:
        self._entry = entry
        self._attr_unique_id = f"{entry.unique_id}_ptz_speed"
        self._attr_device_info = device_info(entry)
        self._attr_native_value = 4

    async def async_added_to_hass(self) -> None:
        await super().async_added_to_hass()
        last = await self.async_get_last_number_data()
        if last and last.native_value is not None:
            self._attr_native_value = last.native_value
        self._entry.runtime_data.session.speed = str(int(self._attr_native_value))

    async def async_set_native_value(self, value: float) -> None:
        self._attr_native_value = value
        self._entry.runtime_data.session.speed = str(int(value))
        self.async_write_ha_state()


class CareCamStreamNumber(StreamEntity, NumberEntity):
    """One numeric video setting of one stream (see stream.py). A value the camera
    does not take raises, and the state stays on what it really has."""

    _attr_native_step = 1
    _attr_mode = NumberMode.BOX

    def __init__(self, coordinator, entry, sid: int, field: stream.Field, lo: int, hi: int, unit: str, icon: str) -> None:
        super().__init__(coordinator, entry, sid, field, icon)
        self._attr_native_min_value, self._attr_native_max_value = lo, hi
        self._attr_native_unit_of_measurement = unit

    @property
    def native_value(self) -> float | None:
        return None if self._value is None else float(self._value)

    async def async_set_native_value(self, value: float) -> None:
        await self._apply(int(value))


def _stream_numbers(coordinator, entry) -> list[CareCamStreamNumber]:
    specs = [
        # the camera's ONVIF options: frame rate 1-30, GOP length 1-400 (it clamps above)
        (stream.FRAME_RATE, 1, 30, "fps", "mdi:filmstrip"),
        (stream.KEYFRAME, 1, 400, "frames", "mdi:key-variant"),
    ]
    return [
        CareCamStreamNumber(coordinator, entry, sid, f, lo, hi, unit, icon)
        for f, lo, hi, unit, icon in specs
        for sid, _ in streams_with(coordinator, f)
    ]


class CareCamVolume(CoordinatorEntity[CareCamCoordinator], NumberEntity):
    _attr_has_entity_name = True
    _attr_translation_key = "speaker_volume"
    _attr_name = "Speaker volume"
    _attr_native_min_value = 0
    _attr_native_max_value = 100
    _attr_native_step = 1
    _attr_native_unit_of_measurement = PERCENTAGE
    _attr_mode = NumberMode.SLIDER
    _attr_entity_category = EntityCategory.CONFIG

    def __init__(
        self, coordinator: CareCamCoordinator, entry: CareCamConfigEntry
    ) -> None:
        super().__init__(coordinator)
        self._entry = entry
        self._attr_unique_id = f"{entry.unique_id}_speaker_volume"
        self._attr_device_info = device_info(entry)

    @property
    def native_value(self) -> float | None:
        cam = (self.coordinator.data or {}).get("camera") or {}
        v = cam.get("Volumn")  # firmware spells it "Volumn"
        try:
            return float(v)
        except (TypeError, ValueError):
            return None

    async def async_set_native_value(self, value: float) -> None:
        try:
            await self._entry.runtime_data.session.send(
                M_SET_VOLUME, {"Volume": int(value)}
            )
        except CareCamError as err:
            raise HomeAssistantError(f"set volume failed: {err}") from err
        await self.coordinator.async_request_refresh()
