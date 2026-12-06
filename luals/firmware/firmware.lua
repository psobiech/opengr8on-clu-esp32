---@meta opengr8on-clu-firmware
-- LuaLS definitions for developing the firmware's own Lua (components/*): names the Lua sources
-- get from outside their file. Not for CLU scripts (they use ../library). Loaded by /.luarc.json.

---C side of the object model and of the extensions (clu_lua.c vm_setup, clu_lua_register_ext);
---removed from _G after the extensions are loaded.
---@type table<string, any>
__clu = {}

---Address of the client of the running `req:` call (clu_lua.c).
---@type string?
__req_from = nil

---OM.LUA's setVar(name, value): assigns a CLU user feature applying its `_type`.
---@type (fun(name: string, value: any))?
setVar = nil

---OM.LUA's getVar(name): reads a CLU user feature.
---@type (fun(name: string): any)?
getVar = nil

-- The MQTT parts (components/clu_mqtt/lua, order in parts.txt) are joined into one chunk, so a
-- part uses the locals of the parts before it. Declared here so each part checks on its own.

-- mqtt_util.lua
---@type table<string, any>
cfg = nil
---@type table<string, table>
objects = nil
---@type table
persist = nil
---@type { init: function[], loop: function[], close: function[] }
HOOKS = nil
---@type string
ROOT = nil
---@type string
NODE = nil
---@type integer
OUTBOX_MAX = nil
---@type integer
PUBS_PER_TICK = nil
---@type integer
EVENTS_MAX = nil
---@type integer
RECV_PER_TICK = nil
---@type fun(value: any): string?
json = nil
---@type fun(object: any, index: integer): any
feat = nil
---@type fun(value: any): ("ON"|"OFF")?
onoff = nil
---@type fun(epoch_seconds: number?): string?
iso_time = nil
---@type fun(value: any): number?
num = nil
---@type table<string, boolean>
TRUE = nil
---@type table<string, boolean>
FALSE = nil
---@type integer
CLS_DOUT = nil
---@type integer
CLS_ROLLER = nil
---@type table<integer, string>
BUTTON_EVENTS = nil
---@type fun(component: string): fun(object: any, options: table): table
on_off_kind = nil

-- mqtt_light.lua
---@type integer
CLS_DIMM = nil
---@type integer
CLS_LEDRGB = nil
---@type integer
CLS_LEDCH = nil
---@type integer
CLS_LEDCCT = nil
---@type fun(text: string, max_depth: integer?): any
jdecode = nil
---@type fun(object: any): table
dimm_light = nil
---@type fun(object: any): table
rgbw_light = nil
---@type fun(object: any, indices: table): table
channel_light = nil
---@type table<string, integer>
LEDCH = nil
---@type table<string, integer>
LEDCCT = nil

-- mqtt_kinds.lua
---@type table<string, fun(object: any, options: table): table>
KINDS = nil

-- mqtt_defaults.lua
---@type table<integer, table>
DEFAULTS = nil
---@type table<integer, table>
MODULE_DEFAULTS = nil
---@type table<integer, string>
MODULE_MODELS = nil

-- mqtt_system.lua
---@type string
DIAG = nil
---@type string
SYS_NAME = nil
---@type table
SYSOBJ = nil
---@type table[]
SYSTEM_ENTITIES = nil
