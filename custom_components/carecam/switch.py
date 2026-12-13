"""On/off controls for CareCam: app video/audio, WDR, name on
video, motion detection and status LED.

State is read back from the camera's config (via the coordinator).
"""

from __future__ import annotations

import asyncio
from collections.abc import Callable
from dataclasses import dataclass
from typing import Any

from homeassistant.components.switch import SwitchEntity
from homeassistant.const import EntityCategory
from homeassistant.core import HomeAssistant
from homeassistant.exceptions import HomeAssistantError
from homeassistant.helpers.entity_platform import AddConfigEntryEntitiesCallback
from homeassistant.helpers.update_coordinator import CoordinatorEntity

from . import CareCamConfigEntry
from .coordinator import CareCamCoordinator
from .entity import device_info
from .inner import (
    IOT_MOTION,
    IOT_STATUS_LAMP,
    M_SET_INNER_OPEN,
    ability,
    inner_open_body,
    iot_open,
)
from . import stream
from .video_entity import StreamEntity, streams_with
from .protocol import CareCamError
from .addon import ADDONS, KEY_ENABLED, AddonCoordinator, AddonEntity, is_enabled


@dataclass(frozen=True, kw_only=True)
class CareCamSwitch:
    key: str
    name: str
    method: str
    body: Callable[[bool], dict[str, Any]]
    # read the current on/off state from the coordinator data
    state: Callable[[dict], bool | None]
    # whether this camera has it (False = skip the entity; None = unknown, keep)
    supported: Callable[[dict], bool | None] = lambda data: True
    # the camera applies it but sends no METHOD+1 reply: send once, don't wait
    no_reply: bool = False
    icon: str | None = None


def _is_one(field: str) -> Callable[[dict], bool | None]:
    """A "0"/"1" field of the Camera config block."""

    def read(data: dict) -> bool | None:
        v = (data.get("camera") or {}).get(field)
        return None if v is None else str(v) == "1"

    return read


def _inner(key: str, name: str, iot_type: int, ability_key: str, icon: str) -> CareCamSwitch:
    """A built-in function switched with its OpenFlag."""
    return CareCamSwitch(
        key=key,
        name=name,
        method=M_SET_INNER_OPEN,
        body=lambda on: inner_open_body(iot_type, on),
        state=lambda data: iot_open(data, iot_type),
        supported=lambda data: ability(data, ability_key),
        icon=icon,
    )


SWITCHES: tuple[CareCamSwitch, ...] = (
    CareCamSwitch(
        key="camera_enabled",
        # Only the CareCam app/cloud: it shows "camera off" there. RTSP video
        # (and so Home Assistant) keeps working (checked live).
        name="App video",
        method="341e",
        body=lambda on: {"Status": "1" if on else "0", "CamID": "0"},  # as the app sends it
        state=_is_one("CamStatus"),
        icon="mdi:cctv",
    ),
    CareCamSwitch(
        key="microphone",
        # Same: only the app's audio; RTSP audio keeps working.
        name="App audio",
        method="3434",
        body=lambda on: {"Status": "1" if on else "0", "CamID": "0"},  # as the app sends it
        state=_is_one("MicroPhoneStatus"),
        icon="mdi:microphone",
    ),
    CareCamSwitch(
        key="wide_dynamic_range",
        name="Wide dynamic range",
        method="346e",
        body=lambda on: {"Status": 1 if on else 0},
        state=_is_one("WDRMode"),
    ),
    CareCamSwitch(
        # shows/hides the "Name on video" text. The app always sends OSDType 1,
        # which its SDK books as OSDCustomSwitch (OSDCommonSwitch is type 0).
        key="show_video_name",
        name="Show name on video",
        method="34d0",
        body=lambda on: {"DisplayFlag": 1 if on else 0, "OSDType": 1},
        state=_is_one("OSDCustomSwitch"),
        no_reply=True,  # live: no 34D1; sometimes a stray 3402 instead
        icon="mdi:closed-caption-outline",
    ),
    _inner("motion_detection", "Motion detection", IOT_MOTION, "MotionAbility", "mdi:motion-sensor"),
    _inner("status_led", "Status LED", IOT_STATUS_LAMP, "StatusLampAbility", "mdi:led-on"),
)


async def async_setup_entry(
    hass: HomeAssistant,
    entry: CareCamConfigEntry,
    async_add_entities: AddConfigEntryEntitiesCallback,
) -> None:
    coordinator = entry.runtime_data.coordinator
    data = coordinator.data or {}
    async_add_entities(
        [
            *(
                CareCamSwitchEntity(coordinator, entry, s)
                for s in SWITCHES
                if s.supported(data) is not False
            ),
            *(
                CareCamSmartEncoding(coordinator, entry, sid)
                for sid, _ in streams_with(coordinator, stream.SMART)
            ),
        ]
    )
    async_add_entities([AddonSwitch(a) for a in entry.runtime_data.addons.values()])


class AddonSwitch(AddonEntity, SwitchEntity):
    """An add-on on or off (its "enabled" key)."""

    key = KEY_ENABLED

    def __init__(self, coordinator: AddonCoordinator) -> None:
        super().__init__(coordinator)
        self._attr_translation_key = coordinator.addon.replace("-", "_")
        self._attr_name = ADDONS[coordinator.addon]

    @property
    def is_on(self) -> bool:
        return is_enabled(self.coordinator.data)

    async def async_turn_on(self, **kwargs: Any) -> None:
        await self.coordinator.async_write({KEY_ENABLED: "1"})

    async def async_turn_off(self, **kwargs: Any) -> None:
        await self.coordinator.async_write({KEY_ENABLED: "0"})


class CareCamSwitchEntity(CoordinatorEntity[CareCamCoordinator], SwitchEntity):
    _attr_has_entity_name = True
    _attr_entity_category = EntityCategory.CONFIG

    def __init__(
        self,
        coordinator: CareCamCoordinator,
        entry: CareCamConfigEntry,
        spec: CareCamSwitch,
    ) -> None:
        super().__init__(coordinator)
        self._entry = entry
        self._spec = spec
        self._attr_translation_key = spec.key
        self._attr_name = spec.name
        self._attr_icon = spec.icon
        self._attr_unique_id = f"{entry.unique_id}_{spec.key}"
        self._attr_device_info = device_info(entry)

    @property
    def is_on(self) -> bool | None:
        return self._spec.state(self.coordinator.data or {})

    async def _apply(self, on: bool) -> None:
        session = self._entry.runtime_data.session
        try:
            if self._spec.no_reply:
                await session.fire(self._spec.method, self._spec.body(on))
                await asyncio.sleep(1)  # let the camera apply it before reading back
            else:
                await session.send(self._spec.method, self._spec.body(on))
        except CareCamError as err:
            raise HomeAssistantError(f"{self._spec.name} failed: {err}") from err
        await self.coordinator.async_refresh()  # now: a second quick toggle must show too

    async def async_turn_on(self, **kwargs: Any) -> None:
        await self._apply(True)

    async def async_turn_off(self, **kwargs: Any) -> None:
        await self._apply(False)


class CareCamSmartEncoding(StreamEntity, SwitchEntity):
    """The encoder's own "smart" mode (SmartEncFlag) of one stream (see stream.py)."""

    def __init__(self, coordinator, entry, sid: int) -> None:
        super().__init__(coordinator, entry, sid, stream.SMART, "mdi:auto-fix")

    @property
    def is_on(self) -> bool | None:
        return None if self._value is None else self._value == 1

    async def async_turn_on(self, **kwargs: Any) -> None:
        await self._apply(1)

    async def async_turn_off(self, **kwargs: Any) -> None:
        await self._apply(0)
