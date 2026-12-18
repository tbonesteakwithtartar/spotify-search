"""Spotify search: search Spotify on a Tessera screen and play what you find, through SpotifyPlus in Home Assistant.

The two settings are a select ("Spotify search pause": how long live search waits after a key) and a switch ("Spotify
search explicit": show songs marked explicit) of plugin.yaml. Everything else lives in Home Assistant, in the scripts
of homeassistant/spotify_search.yaml.
"""
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import select, smart_display, switch
from esphome.const import CONF_ID

DEPENDENCIES = ["smart_display"]

CONF_PAUSE = "pause"
CONF_EXPLICIT = "explicit"

ns = cg.esphome_ns.namespace("spotify_search")
SpotifySearch = ns.class_("SpotifySearch", cg.Component)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(SpotifySearch),
        cv.Optional(CONF_PAUSE): cv.use_id(select.Select),
        cv.Optional(CONF_EXPLICIT): cv.use_id(switch.Switch),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await smart_display.register_plugin(var, __file__)
    if CONF_PAUSE in config:
        cg.add(var.set_pause(await cg.get_variable(config[CONF_PAUSE])))
    if CONF_EXPLICIT in config:
        cg.add(var.set_explicit(await cg.get_variable(config[CONF_EXPLICIT])))
