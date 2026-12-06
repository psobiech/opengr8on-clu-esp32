---@meta opengr8on-clu
-- LuaLS definitions of what the opengr8on CLU firmware gives OM.LUA / USER.LUA scripts beyond
-- standard Lua 5.3: the object model (OBJECT / GATE / SYSTEM), logging and the firmware
-- extensions (MQTT, MySensors). Project objects (DOU1234, CLU221010155, ...) and their typed
-- features / methods come from the project (opengr8on-vscode writes them to .opengr8on/luals).
-- Usage: docs/LUALS.md. Kept in sync with components/clu_lua/prelude.lua,
-- components/clu_mqtt/lua/mqtt_core.lua and components/clu_mysensors/mysensors.lua.

-- ---------------------------------------------------------------------------------------------
-- Object model (components/clu_lua/prelude.lua)
-- ---------------------------------------------------------------------------------------------

---A CLU object: the local CLU, a remote CLU, a TF-Bus module, an IO channel or a virtual object.
---Features and methods are addressed by index, as in the device interface (OM shows them).
---@class OBJECT
---@field _name string object id ("DOU1234", "CLU221010155")
---@field _class integer object class (0 local CLU, 1 remote CLU, 2 TF-Bus module, ...)
OBJECT = {}

---Declares an object; Object Manager writes these calls into OM.LUA. Forms:
---`OBJECT:new(0, ip, "CLU221010155")` local CLU, `OBJECT:new(1, ip, "CLU221010198")` remote CLU,
---`OBJECT:new(2, sn, hwType, "snhex")` TF-Bus module, `OBJECT:new(class, module, channel, "DOU8786")`
---IO channel of a module, `OBJECT:new(class, "STO99999")` virtual object. Declaring a name again
---replaces the earlier object.
---@param class integer
---@param first any
---@param second? any
---@param third? any
---@return OBJECT
function OBJECT:new(class, first, second, third) end

---Reads feature `index`.
---@param index integer
---@return any
function OBJECT:get(index) end

---Writes feature `index`.
---@param index integer
---@param value any
function OBJECT:set(index, value) end

---Calls method `index`. On a remote CLU, `execute(0, "<lua>")` runs Lua there; inside an event
---handler the call waits for the reply without blocking the CLU.
---@param index integer
---@param ... any
---@return any
function OBJECT:execute(index, ...) end

---Adds a handler for event `index` (on the local CLU: 0 OnInit, 13 OnTimeChange). Handlers run as
---coroutines; an error is logged and does not stop the other handlers.
---@param index integer
---@param handler fun()
function OBJECT:add_event(index, handler) end

---The local GATE; same object model as OBJECT. `GATE:new(5000, ip, netmask, gateway, "", "")`
---declares the GATE itself (served as the local CLU).
---@type OBJECT
GATE = OBJECT

---@class SYSTEM
SYSTEM = {}

---Starts the CLU: drivers, then the OnInit event of the local CLU. Called once by MAIN.LUA.
function SYSTEM.Init() end

---One pass of the main loop: drivers, timers, events, client reports. MAIN.LUA runs
---`repeat SYSTEM.Loop() until false`.
function SYSTEM.Loop() end

---Sleeps `ms` milliseconds; the first argument is ignored.
---@param unused any
---@param ms? integer
function SYSTEM.Wait(unused, ms) end

---Answers the CLU liveness check: the serial number in hex (`"emergency"` in emergency mode).
---MAIN.LUA may define its own.
---@return string
function checkAlive() end

-- ---------------------------------------------------------------------------------------------
-- Logging: telnet port 23 / Object Manager Diagnostics > Logs
-- ---------------------------------------------------------------------------------------------

---@param ... any
function logDebug(...) end

---@param ... any
function logInfo(...) end

---Same as logInfo.
---@param ... any
function log(...) end

---@param ... any
function logWarning(...) end

---@param ... any
function logError(...) end

---Logged at INFO (there is no console on the CLU).
---@param ... any
function print(...) end

-- ---------------------------------------------------------------------------------------------
-- MQTT / Home Assistant (components/clu_mqtt, menuconfig CLU_MQTT). See README "MQTT / Home Assistant".
-- ---------------------------------------------------------------------------------------------

---@alias MQTTKind
---| "switch"
---| "light"         # DIMM / LED_CHANNEL brightness, LED_CCT + colour temperature, LEDRGB RGBW, else ON/OFF
---| "binary_sensor"
---| "sensor"
---| "number"
---| "text"          # `max` = length
---| "select"        # `map = {[value] = "option"}`
---| "climate"       # Thermostat v2
---| "cover"
---| "event"
---| "button"
---| "module"

---@class MQTTExposeOptions
---@field kind MQTTKind
---@field name? string replaces the object's label
---@field name_suffix? string appended to the object's label
---@field subdevice? boolean the object of a module as its own Home Assistant device under the module
---@field feature? integer feature index the entity reads / writes (default 0)
---@field on? integer switch / light: method index for ON (with `off`; default SwitchOn / set 1)
---@field off? integer switch / light: method index for OFF (with `on`)
---@field unit? string
---@field device_class? string|false `false`: none (event)
---@field state_class? string
---@field icon? string
---@field entity_category? "config"|"diagnostic"
---@field events? table<integer, string> event: event index -> event type
---@field text? boolean sensor: text state
---@field map? table<any, string> sensor: enum labels; select: value -> option
---@field fn? fun(value: any): any sensor / binary_sensor: transforms the value
---@field min? number number
---@field max? number number: maximum; text: maximum length
---@field step? number number (default 0.001)
---@field mode? "box"|"slider"|"auto" number (default "box")
---@field read? fun(object: OBJECT): any number / text / select: instead of the feature
---@field write? fun(object: OBJECT, value: any) number / text / select: instead of the feature
---@field execute? integer button: method index called on press
---@field args? any[] button: arguments for `execute`
---@field press? fun(object: OBJECT) button: instead of `execute`

---@class MQTT
---@field root string topic root, e.g. "opengr8on/CLU221010155"
MQTT = {}

---Replaces the default Home Assistant mapping of an object or a CLU user feature. May be called
---several times for one object (several entities), before or after OM.LUA declares it.
---@param object OBJECT|string object, its id, or the name of a CLU user feature
---@param options MQTTKind|MQTTExposeOptions
function MQTT.expose(object, options) end

---Hides an object or user feature from MQTT; `"system"` hides the firmware entities.
---@param object OBJECT|string
function MQTT.hide(object) end

---@return boolean
function MQTT.connected() end

---Publishes on any topic (QoS 0).
---@param topic string
---@param payload any sent as tostring(payload)
---@param retain? boolean
---@return boolean queued
function MQTT.publish(topic, payload, retain) end

-- ---------------------------------------------------------------------------------------------
-- MySensors (components/clu_mysensors, menuconfig CLU_MYSENSORS). See docs/MYSENSORS.md.
-- ---------------------------------------------------------------------------------------------

---@class MySensorsMessage
---@field node integer
---@field child integer
---@field cmd integer MySensors.C
---@field ack integer
---@field type integer V_ / I_ / S_ type, by `cmd`
---@field payload string

---@class MySensorsHandle

---@class MySensorsChild
---@field type integer S_ type
---@field desc string

---@class MySensorsNode
---@field sketch? string
---@field version? string
---@field lib? string
---@field type? integer
---@field battery? integer
---@field age_ms integer
---@field children table<integer, MySensorsChild>

---@class MySensorsStatus
---@field connected boolean
---@field version string
---@field rx integer
---@field tx integer
---@field dropped integer
---@field bad integer
---@field rx_bytes integer
---@field link "unknown"|"silent"|"echo"|"garbage"|"ok"
---@field trace boolean

---@class MySensorsSlot
---@field module string
---@field sn integer
---@field kind "din"|"dout"
---@field channel integer
---@field node integer
---@field child integer
---@field vtype integer

---@class MySensors
MySensors = {}

---Command types.
MySensors.C = { C_PRESENTATION = 0, C_SET = 1, C_REQ = 2, C_INTERNAL = 3, C_STREAM = 4 }

---Presentation (sensor) types.
MySensors.S = {
  S_DOOR = 0, S_MOTION = 1, S_SMOKE = 2, S_LIGHT = 3, S_BINARY = 3, S_DIMMER = 4, S_COVER = 5,
  S_TEMP = 6, S_HUM = 7, S_BARO = 8, S_WIND = 9, S_RAIN = 10, S_UV = 11, S_WEIGHT = 12,
  S_POWER = 13, S_HEATER = 14, S_DISTANCE = 15, S_LIGHT_LEVEL = 16, S_ARDUINO_NODE = 17,
  S_ARDUINO_REPEATER_NODE = 18, S_LOCK = 19, S_IR = 20, S_WATER = 21, S_AIR_QUALITY = 22,
  S_CUSTOM = 23, S_DUST = 24, S_SCENE_CONTROLLER = 25, S_RGB_LIGHT = 26, S_RGBW_LIGHT = 27,
  S_COLOR_SENSOR = 28, S_HVAC = 29, S_MULTIMETER = 30, S_SPRINKLER = 31, S_WATER_LEAK = 32,
  S_SOUND = 33, S_VIBRATION = 34, S_MOISTURE = 35, S_INFO = 36, S_GAS = 37, S_GPS = 38,
}

---Variable (value) types.
MySensors.V = {
  V_TEMP = 0, V_HUM = 1, V_STATUS = 2, V_LIGHT = 2, V_PERCENTAGE = 3, V_DIMMER = 3,
  V_PRESSURE = 4, V_FORECAST = 5, V_RAIN = 6, V_RAINRATE = 7, V_WIND = 8, V_GUST = 9,
  V_DIRECTION = 10, V_UV = 11, V_WEIGHT = 12, V_DISTANCE = 13, V_IMPEDANCE = 14, V_ARMED = 15,
  V_TRIPPED = 16, V_WATT = 17, V_KWH = 18, V_SCENE_ON = 19, V_SCENE_OFF = 20,
  V_HVAC_FLOW_STATE = 21, V_HVAC_SPEED = 22, V_LIGHT_LEVEL = 23, V_VAR1 = 24, V_VAR2 = 25,
  V_VAR3 = 26, V_VAR4 = 27, V_VAR5 = 28, V_UP = 29, V_DOWN = 30, V_STOP = 31, V_IR_SEND = 32,
  V_IR_RECEIVE = 33, V_FLOW = 34, V_VOLUME = 35, V_LOCK_STATUS = 36, V_LEVEL = 37,
  V_VOLTAGE = 38, V_CURRENT = 39, V_RGB = 40, V_RGBW = 41, V_ID = 42, V_UNIT_PREFIX = 43,
  V_HVAC_SETPOINT_COOL = 44, V_HVAC_SETPOINT_HEAT = 45, V_HVAC_FLOW_MODE = 46, V_TEXT = 47,
  V_CUSTOM = 48, V_POSITION = 49, V_IR_RECORD = 50,
}

---Internal message types.
MySensors.I = {
  I_BATTERY_LEVEL = 0, I_TIME = 1, I_VERSION = 2, I_ID_REQUEST = 3, I_ID_RESPONSE = 4,
  I_INCLUSION_MODE = 5, I_CONFIG = 6, I_FIND_PARENT = 7, I_FIND_PARENT_RESPONSE = 8,
  I_LOG_MESSAGE = 9, I_CHILDREN = 10, I_SKETCH_NAME = 11, I_SKETCH_VERSION = 12, I_REBOOT = 13,
  I_GATEWAY_READY = 14, I_REQUEST_SIGNING = 15, I_GET_NONCE = 16, I_GET_NONCE_RESPONSE = 17,
  I_HEARTBEAT = 18, I_HEARTBEAT_REQUEST = 18, I_PRESENTATION = 19, I_DISCOVER = 20,
  I_DISCOVER_RESPONSE = 21, I_HEARTBEAT_RESPONSE = 22,
}

---Calls `handler(value, msg)` on every C_SET from a node; nil node / child / vtype = any. `value` is
---a number, or a string for text types (V_TEXT, V_RGB, ...).
---@param node integer?
---@param child integer?
---@param vtype integer?
---@param handler fun(value: number|string, msg: MySensorsMessage)
---@return MySensorsHandle
function MySensors.on(node, child, vtype, handler) end

---Calls `handler(msg)` on every message.
---@param handler fun(msg: MySensorsMessage)
---@return MySensorsHandle
function MySensors.onMessage(handler) end

---Removes a handler added by on / onMessage.
---@param handle MySensorsHandle
function MySensors.off(handle) end

---Sends C_SET to a node (true -> 1, false -> 0).
---@param node integer
---@param child integer
---@param vtype integer
---@param value number|string|boolean
---@param ack? boolean
---@return boolean sent
function MySensors.send(node, child, vtype, value, ack) end

---Sends C_REQ: the node answers with a C_SET.
---@param node integer
---@param child integer
---@param vtype integer
---@return boolean sent
function MySensors.request(node, child, vtype) end

---Sends C_INTERNAL (e.g. MySensors.I.I_REBOOT).
---@param node integer
---@param child integer
---@param itype integer
---@param payload? number|string|boolean
---@return boolean sent
function MySensors.internal(node, child, itype, payload) end

---Sends any message.
---@param node integer
---@param child integer
---@param cmd integer
---@param type integer
---@param payload? number|string|boolean
---@param ack? boolean
---@return boolean sent
function MySensors.raw(node, child, cmd, type, payload, ack) end

---Last value seen or sent and its age in ms; nil when none.
---@param node integer
---@param child integer
---@param vtype integer
---@return number|string|nil value
---@return integer? age_ms
function MySensors.get(node, child, vtype) end

---@return table<integer, MySensorsNode>
function MySensors.nodes() end

---@return MySensorsStatus
function MySensors.status() end

---Logs every gateway line (both directions) at INFO.
---@param on boolean
function MySensors.trace(on) end

---Sensors bound to channels of the emulated IO_MODULE_DIN_8 modules in OM.
---@return MySensorsSlot[]
function MySensors.slots() end

---Frees the channels of a node (or one child), e.g. after removing the node.
---@param node integer
---@param child? integer
---@return integer freed
function MySensors.unmap(node, child) end
