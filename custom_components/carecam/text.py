"""Name shown on the video (OSD) for CareCam."""

from __future__ import annotations

from homeassistant.components.text import TextEntity, TextMode
from homeassistant.const import EntityCategory
from homeassistant.core import HomeAssistant
from homeassistant.exceptions import HomeAssistantError, ServiceValidationError
from homeassistant.helpers.entity_platform import AddConfigEntryEntitiesCallback
from homeassistant.helpers.update_coordinator import CoordinatorEntity

from . import CareCamConfigEntry
from .coordinator import CareCamCoordinator
from .entity import device_info
from .protocol import CareCamError
from .addon import KEY_PASS, KEY_SSID, WIFI_REPEATER, AddonEntity

M_OSD = "341c"


async def async_setup_entry(
    hass: HomeAssistant,
    entry: CareCamConfigEntry,
    async_add_entities: AddConfigEntryEntitiesCallback,
) -> None:
    async_add_entities([CareCamOsdName(entry.runtime_data.coordinator, entry)])
    if repeater := entry.runtime_data.addons.get(WIFI_REPEATER):
        async_add_entities([WifiRepeaterName(repeater), WifiRepeaterPassword(repeater)])


class CareCamOsdName(CoordinatorEntity[CareCamCoordinator], TextEntity):
    _attr_has_entity_name = True
    _attr_translation_key = "video_name"
    _attr_name = "Name on video"
    _attr_native_max = 32
    _attr_entity_category = EntityCategory.CONFIG

    def __init__(
        self, coordinator: CareCamCoordinator, entry: CareCamConfigEntry
    ) -> None:
        super().__init__(coordinator)
        self._entry = entry
        self._attr_unique_id = f"{entry.unique_id}_video_name"
        self._attr_device_info = device_info(entry)

    def _cam(self) -> dict:
        return (self.coordinator.data or {}).get("camera") or {}

    @property
    def native_value(self) -> str | None:
        return self._cam().get("OSDName")

    async def async_set_value(self, value: str) -> None:
        position = int(self._cam().get("OSDPosition") or 0)
        try:
            await self._entry.runtime_data.session.send(
                M_OSD, {"Position": position, "Name": value}
            )
        except CareCamError as err:
            raise HomeAssistantError(f"set video name failed: {err}") from err
        await self.coordinator.async_request_refresh()


PASSWORD_MASK = "********"  # 8 characters: a valid value for the length check


class WifiRepeaterText(AddonEntity, TextEntity):
    """One key of the wifi-repeater add-on's config."""

    _attr_entity_category = EntityCategory.CONFIG

    @property
    def native_value(self) -> str | None:
        return self.coordinator.data.get(self.key)

    async def async_set_value(self, value: str) -> None:
        size = len(value.encode())  # hostapd counts bytes
        if not self._attr_native_min <= size <= self._attr_native_max or any(
            c in value for c in "\r\n"
        ):
            raise ServiceValidationError(
                f"{self.name}: {self._attr_native_min} to {self._attr_native_max}"
                " bytes, no line breaks"
            )
        await self.coordinator.async_write({self.key: value})


class WifiRepeaterName(WifiRepeaterText):
    """The name (SSID) of the repeater's network."""

    key = KEY_SSID
    _attr_translation_key = "wifi_repeater_name"
    _attr_name = "Wi-Fi repeater name"
    _attr_native_min = 1
    _attr_native_max = 32


class WifiRepeaterPassword(WifiRepeaterText):
    """The WPA2 password of the repeater's network."""

    key = KEY_PASS
    _attr_translation_key = "wifi_repeater_password"
    _attr_name = "Wi-Fi repeater password"
    _attr_mode = TextMode.PASSWORD
    _attr_native_min = 8
    _attr_native_max = 63

    @property
    def native_value(self) -> str | None:
        """A mask, never the password: the state is in the recorder and visible to
        every Home Assistant user (TextMode.PASSWORD only hides the input box)."""
        return PASSWORD_MASK if self.coordinator.data.get(self.key) else None

    async def async_set_value(self, value: str) -> None:
        if value != PASSWORD_MASK:  # the mask sent back unchanged: keep the password
            await super().async_set_value(value)
