"""Lens switch (wide/tele), night vision mode, orientation and PTZ presets."""

from __future__ import annotations

import voluptuous as vol

from homeassistant.components.select import SelectEntity
from homeassistant.const import EntityCategory
from homeassistant.core import HomeAssistant
from homeassistant.exceptions import HomeAssistantError
from homeassistant.helpers import config_validation as cv, entity_platform
from homeassistant.helpers.entity_platform import AddConfigEntryEntitiesCallback
from homeassistant.helpers.update_coordinator import CoordinatorEntity

from . import CareCamConfigEntry
from .coordinator import CareCamCoordinator, find_key
from .entity import device_info
from .protocol import CareCamError

LENSES = {"wide": 0, "tele": 1}

# IRRedMode values from the app (IRModeEnum)
NIGHT_VISION = {
    "auto": 0,
    "auto_no_lamp": 1,
    "full_color": 2,
    "natural": 3,
    "infrared": 4,
}
M_IR_MODE = "342e"

# InversionType (set via {Inversion, CamID}); values from InversionTypeEnum
ORIENTATION = {"normal": 1, "flip": 2, "mirror": 4, "flip_mirror": 8}
M_INVERSION = "341a"

# PTZ presets: go to = 3428 with PTZType 1; save/delete = 3422 with SetCmd 1/2
M_PTZ = "3428"
M_PRESET = "3422"
PRESET_ID = vol.All(vol.Coerce(int), vol.Range(min=1, max=255))


async def async_setup_entry(
    hass: HomeAssistant,
    entry: CareCamConfigEntry,
    async_add_entities: AddConfigEntryEntitiesCallback,
) -> None:
    coordinator = entry.runtime_data.coordinator
    async_add_entities(
        [
            CareCamLensSelect(coordinator, entry),
            CareCamNightVision(coordinator, entry),
            CareCamOrientation(coordinator, entry),
            CareCamPreset(coordinator, entry),
        ]
    )
    platform = entity_platform.async_get_current_platform()
    platform.async_register_entity_service(
        "save_preset",
        {vol.Required("preset_id"): PRESET_ID, vol.Optional("name"): cv.string},
        "async_save_preset",
    )
    platform.async_register_entity_service(
        "delete_preset", {vol.Required("preset_id"): PRESET_ID}, "async_delete_preset"
    )


class _Base(CoordinatorEntity[CareCamCoordinator], SelectEntity):
    _attr_has_entity_name = True

    def __init__(
        self, coordinator: CareCamCoordinator, entry: CareCamConfigEntry, key: str
    ) -> None:
        super().__init__(coordinator)
        self._entry = entry
        self._attr_unique_id = f"{entry.unique_id}_{key}"
        self._attr_device_info = device_info(entry)

    def _cam(self) -> dict:
        return (self.coordinator.data or {}).get("camera") or {}


class CareCamOrientation(_Base):
    _attr_translation_key = "orientation"
    _attr_name = "Image orientation"
    _attr_options = list(ORIENTATION)
    _attr_entity_category = EntityCategory.CONFIG

    def __init__(self, coordinator, entry) -> None:
        super().__init__(coordinator, entry, "orientation")

    @property
    def current_option(self) -> str | None:
        cur = str(self._cam().get("InversionType"))
        return next((k for k, v in ORIENTATION.items() if str(v) == cur), None)

    async def async_select_option(self, option: str) -> None:
        try:
            await self._entry.runtime_data.session.send(
                M_INVERSION, {"Inversion": ORIENTATION[option], "CamID": 0}
            )
        except CareCamError as err:
            raise HomeAssistantError(f"orientation failed: {err}") from err
        await self.coordinator.async_request_refresh()


class CareCamLensSelect(_Base):
    _attr_translation_key = "lens"
    _attr_name = "Lens"
    _attr_options = list(LENSES)

    def __init__(self, coordinator, entry) -> None:
        super().__init__(coordinator, entry, "lens")

    @property
    def current_option(self) -> str | None:
        sensor = self._cam().get("Sensor") or {}
        cur = str(sensor.get("CurrentLenID"))
        return next((k for k, v in LENSES.items() if str(v) == cur), None)

    async def async_select_option(self, option: str) -> None:
        try:
            await self._entry.runtime_data.session.set_lens(LENSES[option])
        except CareCamError as err:
            raise HomeAssistantError(f"lens switch failed: {err}") from err
        await self.coordinator.async_request_refresh()


class CareCamNightVision(_Base):
    _attr_translation_key = "night_vision"
    _attr_name = "Night vision"
    _attr_options = list(NIGHT_VISION)
    _attr_entity_category = EntityCategory.CONFIG

    def __init__(self, coordinator, entry) -> None:
        super().__init__(coordinator, entry, "night_vision")

    @property
    def current_option(self) -> str | None:
        cur = str(self._cam().get("IRRedMode"))
        return next((k for k, v in NIGHT_VISION.items() if str(v) == cur), None)

    async def async_select_option(self, option: str) -> None:
        try:
            await self._entry.runtime_data.session.send(
                M_IR_MODE, {"IRRedMode": NIGHT_VISION[option]}
            )
        except CareCamError as err:
            raise HomeAssistantError(f"night vision failed: {err}") from err
        await self.coordinator.async_request_refresh()


class CareCamPreset(_Base):
    """Go to a saved PTZ preset. Use the save_preset service to store one."""

    _attr_translation_key = "ptz_preset"
    _attr_name = "PTZ preset"
    _attr_icon = "mdi:map-marker-radius"

    def __init__(self, coordinator, entry) -> None:
        super().__init__(coordinator, entry, "ptz_preset")

    def _presets(self) -> dict[str, str]:
        """Option label -> PresetID, from the camera's PTZ config."""
        presets: dict[str, str] = {}
        for p in find_key((self.coordinator.data or {}).get("ptz"), "PreSets") or []:
            if not isinstance(p, dict):
                continue
            pid = p.get("PresetID", p.get("PresetId"))
            if pid is None:
                continue
            name = str(p.get("Name") or "").strip()
            presets[f"{pid}: {name}" if name else str(pid)] = str(pid)
        return presets

    @property
    def options(self) -> list[str]:
        return list(self._presets())

    @property
    def current_option(self) -> str | None:
        return None  # an action, not a state: the camera may have moved since

    async def _send(self, method: str, body: dict, what: str) -> None:
        try:
            await self._entry.runtime_data.session.send(method, body)
        except CareCamError as err:
            raise HomeAssistantError(f"{what} failed: {err}") from err

    async def async_select_option(self, option: str) -> None:
        pid = self._presets().get(option)
        if pid is None:
            raise HomeAssistantError(f"unknown preset {option!r}")
        await self._send(M_PTZ, {"PTZType": "1", "PresetID": pid}, "go to preset")

    async def async_save_preset(self, preset_id: int, name: str | None = None) -> None:
        """Store the current position as preset `preset_id`."""
        await self._send(
            M_PRESET,
            {
                "SetCmd": "1",
                "PresetID": str(preset_id),
                "Name": name or f"Preset {preset_id}",
                "PicID": "",  # the app puts a cloud snapshot file id here
            },
            "save preset",
        )
        await self.coordinator.async_refresh()  # now, so the new preset is listed

    async def async_delete_preset(self, preset_id: int) -> None:
        await self._send(
            M_PRESET, {"SetCmd": "2", "PresetID": str(preset_id)}, "delete preset"
        )
        await self.coordinator.async_refresh()
