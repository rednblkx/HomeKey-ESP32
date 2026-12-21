"""Experimental local Home Assistant adapter for signed HomeKey events."""
from datetime import timedelta
import logging

import voluptuous as vol
from homeassistant.components import mqtt
from homeassistant.const import EVENT_HOMEASSISTANT_STOP
from homeassistant.core import callback
from homeassistant.helpers.event import async_track_time_interval
from homeassistant.exceptions import HomeAssistantError

from .verifier import Verifier, is_hex

DOMAIN = "homekey_signed_auth"
_LOGGER = logging.getLogger(__name__)


def hex_field(length):
    def validate(value):
        if not is_hex(value, length):
            raise vol.Invalid(f"Expected {length} lowercase hex characters")
        return value
    return validate


CONFIG_SCHEMA = vol.Schema({
    DOMAIN: vol.Schema({
        vol.Required("auth_topic"): mqtt.valid_publish_topic,
        vol.Required("public_key"): hex_field(64),
        vol.Required("reader_id"): hex_field(16),
        vol.Required("authorized"): vol.All([{
            vol.Required("issuer_id"): hex_field(16),
            vol.Required("endpoint_id"): hex_field(12),
        }], vol.Length(min=1)),
    }),
}, extra=vol.ALLOW_EXTRA)


async def async_setup(hass, config):
    settings = config[DOMAIN]
    verifier = Verifier(settings["public_key"], settings["reader_id"],
                        [(item["issuer_id"], item["endpoint_id"])
                         for item in settings["authorized"]])
    topic = settings["auth_topic"] + "/signed"
    if not await mqtt.async_wait_for_mqtt_client(hass):
        _LOGGER.error("MQTT unavailable; signed authorization not started")
        return False

    async def publish_challenge(_now=None):
        try:
            await mqtt.async_publish(hass, topic + "/challenge",
                                     verifier.current_challenge(), qos=0, retain=False)
        except HomeAssistantError:
            _LOGGER.debug("MQTT unavailable; waiting for next challenge interval")

    @callback
    def receive(message):
        result = verifier.accept(message.payload, retained=message.retain)
        if result is not None:
            hass.bus.async_fire(DOMAIN, result)
            hass.async_create_task(publish_challenge())

    unsubscribe = await mqtt.async_subscribe(hass, topic, receive, qos=0)
    stop_interval = async_track_time_interval(hass, publish_challenge, timedelta(seconds=2))

    @callback
    def stop(_event):
        stop_interval()
        unsubscribe()
        verifier.challenge = None

    hass.bus.async_listen_once(EVENT_HOMEASSISTANT_STOP, stop)
    await publish_challenge()
    return True
