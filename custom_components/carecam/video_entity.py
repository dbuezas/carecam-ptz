"""Base of the video-setting entities (select, number, switch): one per stream and setting.

The main stream keeps the ids and names these entities had when they were main-only.
Sub and Low ("Sub frame rate", ...) start disabled: most setups never need them.
"""

from __future__ import annotations

from homeassistant.const import EntityCategory
from homeassistant.exceptions import HomeAssistantError
from homeassistant.helpers.update_coordinator import CoordinatorEntity

from . import stream
from .coordinator import CareCamCoordinator
from .entity import device_info
from .protocol import CareCamError


class StreamEntity(CoordinatorEntity[CareCamCoordinator]):
    _attr_has_entity_name = True
    _attr_entity_category = EntityCategory.CONFIG

    def __init__(self, coordinator, entry, sid: int, field: stream.Field, icon: str) -> None:
        super().__init__(coordinator)
        self._entry = entry
        self._sid = sid
        self._field = field
        name = stream.STREAM_NAMES.get(sid, f"Stream {sid}")
        if sid == 0:
            self._attr_unique_id = f"{entry.unique_id}_{field.key}"
            self._attr_translation_key = field.key
        else:
            self._attr_unique_id = f"{entry.unique_id}_{name.lower()}_{field.key}"
            self._attr_translation_key = f"stream_{field.key}"
            self._attr_translation_placeholders = {"stream": name}
            self._attr_entity_registry_enabled_default = False
        self._attr_device_info = device_info(entry)
        self._attr_icon = icon

    def _stream(self) -> dict:
        return ((self.coordinator.data or {}).get("streams") or {}).get(self._sid, {})

    @property
    def _value(self) -> int | None:
        return self._stream().get(self._field.key)

    async def _apply(self, value: int) -> None:
        try:
            await stream.apply(
                self._entry.runtime_data.session,
                self._stream(),
                self._field,
                value,
                self.coordinator.read_streams,
            )
        except CareCamError as err:
            raise HomeAssistantError(f"set {self._field.key} failed: {err}") from err
        finally:
            await self.coordinator.async_request_refresh()


def streams_with(coordinator, field: stream.Field) -> list[tuple[int, dict]]:
    """The streams that report this setting."""
    data = (coordinator.data or {}).get("streams") or {}
    return [(sid, s) for sid, s in sorted(data.items()) if s.get(field.key) is not None]
