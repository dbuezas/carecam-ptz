"""Speaker for CareCam: TTS and audio playback over the local audio channel.

A stock camera plays these clips at one fixed level, whatever its speaker volume
setting (tested), so the clip itself is scaled by that setting before it is sent.
A camera with the speaker-volume-works add-on (its bridge lists it at GET /addons)
applies the volume itself: then the clip is sent as it is.
"""

from __future__ import annotations

import asyncio
import logging

import aiohttp

from homeassistant.components import ffmpeg, media_source
from homeassistant.components.media_player import (
    MediaPlayerEntity,
    MediaPlayerEntityFeature,
    MediaPlayerState,
    MediaType,
    async_process_play_media_url,
)
from homeassistant.const import CONF_HOST
from homeassistant.core import HomeAssistant
from homeassistant.exceptions import HomeAssistantError
from homeassistant.helpers.aiohttp_client import async_get_clientsession
from homeassistant.helpers.entity_platform import AddConfigEntryEntitiesCallback

from . import CareCamConfigEntry
from .entity import device_info
from .protocol import CareCamError

_LOGGER = logging.getLogger(__name__)


async def async_setup_entry(
    hass: HomeAssistant,
    entry: CareCamConfigEntry,
    async_add_entities: AddConfigEntryEntitiesCallback,
) -> None:
    async_add_entities([CareCamSpeaker(hass, entry)])


class CareCamSpeaker(MediaPlayerEntity):
    _attr_has_entity_name = True
    _attr_name = "Speaker"
    _attr_translation_key = "speaker"
    _attr_supported_features = MediaPlayerEntityFeature.PLAY_MEDIA
    _attr_media_content_type = MediaType.MUSIC

    def __init__(self, hass: HomeAssistant, entry: CareCamConfigEntry) -> None:
        self._entry = entry
        self._attr_unique_id = f"{entry.unique_id}_speaker"
        self._attr_device_info = device_info(entry)
        self._attr_state = MediaPlayerState.IDLE

    async def async_play_media(
        self, media_type: str, media_id: str, **kwargs: object
    ) -> None:
        if media_source.is_media_source_id(media_id):
            sourced = await media_source.async_resolve_media(
                self.hass, media_id, self.entity_id
            )
            media_id = sourced.url
        media_id = async_process_play_media_url(self.hass, media_id)
        # fetch the audio
        try:
            session = async_get_clientsession(self.hass)
            async with session.get(media_id) as resp:
                resp.raise_for_status()
                src = await resp.read()
        except Exception as err:  # noqa: BLE001
            raise HomeAssistantError(f"could not fetch audio: {err}") from err
        gain = await self._gain()
        if gain == 0:
            _LOGGER.debug("speaker volume is 0: not playing %s", media_id)
            return
        # convert to G.711 mu-law, 8 kHz, mono, raw
        mulaw = await self._to_mulaw(src, gain)
        self._attr_state = MediaPlayerState.PLAYING
        self.async_write_ha_state()
        try:
            await self._entry.runtime_data.session.play_audio("hatts", mulaw)
        except CareCamError as err:
            raise HomeAssistantError(f"playback failed: {err}") from err
        finally:
            self._attr_state = MediaPlayerState.IDLE
            self.async_write_ha_state()

    async def _gain(self) -> float:
        """The camera's speaker volume (0-100) as an amplitude factor, squared like
        most volume controls (50 % is about -12 dB). No reading yet: full level.
        The camera applies it itself (speaker-volume-works): 1, or 0 when muted."""
        data = self._entry.runtime_data.coordinator.data or {}
        try:
            v = max(0.0, min(float((data.get("camera") or {}).get("Volumn")), 100.0))  # firmware spells it "Volumn"
        except (TypeError, ValueError):
            return 1.0
        if v and "speaker-volume-works" in await self._addons():
            return 1.0
        return (v / 100) ** 2

    async def _addons(self) -> list[str]:
        """Add-ons on the camera, from its bridge (none on a stock camera)."""
        try:
            async with async_get_clientsession(self.hass).get(
                f"http://{self._entry.data[CONF_HOST]}/addons", timeout=aiohttp.ClientTimeout(total=3)
            ) as r:
                return (await r.text()).split() if r.status == 200 else []
        except (aiohttp.ClientError, TimeoutError):
            return []

    async def _to_mulaw(self, src: bytes, gain: float) -> bytes:
        binary = ffmpeg.get_ffmpeg_manager(self.hass).binary
        proc = await asyncio.create_subprocess_exec(
            binary,
            "-hide_banner", "-loglevel", "error",
            "-i", "pipe:0",
            "-af", f"volume={gain:.4f}",
            "-ar", "8000", "-ac", "1", "-f", "mulaw", "pipe:1",
            stdin=asyncio.subprocess.PIPE,
            stdout=asyncio.subprocess.PIPE,
            stderr=asyncio.subprocess.PIPE,
        )
        out, err = await proc.communicate(src)
        if proc.returncode or not out:
            raise HomeAssistantError(f"audio conversion failed: {err[:200]!r}")
        return out
