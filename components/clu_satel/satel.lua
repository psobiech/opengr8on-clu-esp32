-- GATE ALARM objects (interfaces object_satel_v1.xml, object_satel_zone_v1.xml,
-- object_satel_input_v1.xml, object_satel_output_v1.xml), declared in OM.LUA as GATE:new(103, "SAT1234"),
-- GATE:new(100, ...), GATE:new(101, ...), GATE:new(102, ...). Loaded after objects.lua.
--
-- The C task (clu_satel.c) keeps the connection to the ETHM module and polls the panel; this file
-- pushes the Satel object's settings to it (__clu.satel_config, at SYSTEM.Loop after a change),
-- queues the commands (__clu.satel_command) and turns the state changes from __clu.satel_poll into
-- events. Satel words: a SatelZone is a partition, a SatelInput a zone (input), a SatelOutput an output.
local clu = __clu
local OBJECTS = __objects
local HOOKS = __hooks
local defclass = __defclass

local SATEL, ZONE, INPUT, OUTPUT = 103, 100, 101, 102
local CMD_FORCE_ARM, CMD_DISARM, CMD_OUTPUTS_ON, CMD_OUTPUTS_OFF = 0xA0, 0x84, 0x88, 0x89
local POLL_PER_TICK = 16
local NO_CODE = string.rep("f", 16)

local bitmaps = { [ZONE] = "", [INPUT] = "", [OUTPUT] = "" } -- last state from the panel ("" = all 0)
local members = { [ZONE] = {}, [INPUT] = {}, [OUTPUT] = {} } -- objects in declaration order
local satel -- the Satel object (one per GATE)
local dirty -- its settings changed: pushed to the C side at the next SYSTEM.Loop

-- User code: up to 16 hex digits, padded with f. nil: not a code (or all f), the admin code is used.
local function parse_code(text)
  text = tostring(text == nil and "" or text)
  if #text > 16 then error("Satel: password too long", 0) end
  local padded = (text .. string.rep("f", 16 - #text)):lower()
  if not padded:match("^%x+$") or padded == NO_CODE then return nil end
  return padded
end

local function code_text(code)
  return (code:gsub("f+$", ""))
end

local function bit_of(bitmap, index)
  local byte = bitmap:byte(index // 8 + 1) or 0
  return (byte >> (index % 8)) & 1
end

local function number_of(value, default_value)
  return math.floor(tonumber(value) or default_value)
end

local function online()
  local is_online = clu.satel_status()
  return is_online
end

-- ---------------------------------------------------------------------------------------------
-- Satel (class 103). Features: 0 State, 1 LastError, 2 IP, 3 Port, 4 AdminPassword, 5 UpdateTime [ms],
-- 6 EncryptionEnabled, 7 EncryptionKey. Events: 0 OnConnected, 1 OnDisconnected, 2 OnError.
-- ---------------------------------------------------------------------------------------------
local Satel = defclass(SATEL, {})
function Satel.init(object)
  if satel and satel._name ~= object._name and OBJECTS[satel._name] == satel then
    error("Satel: already exists", 0)
  end
  satel = object
  local features = object._f
  features[2], features[3], features[4], features[5], features[6], features[7] =
    "0.0.0.0", 7094, parse_code("1111"), 1000, 0, "satel"
  dirty = true
end

local function setting(idx, convert)
  Satel.S[idx] = function(object, value)
    local converted = convert(value)
    if converted ~= nil then
      object._f[idx] = converted
      dirty = true
    end
  end
end

Satel.G[0] = function() return online() and 1 or 0 end
Satel.G[1] = function() return select(2, clu.satel_status()) end
Satel.S[0] = function() end -- read-only
Satel.S[1] = function() end
setting(2, function(value) -- IP; not an address: ignored
  local parts = { tostring(value):match("^(%d+)%.(%d+)%.(%d+)%.(%d+)$") }
  if #parts ~= 4 then return nil end
  for i = 1, 4 do
    parts[i] = tonumber(parts[i])
    if parts[i] > 255 then return nil end
  end
  return table.concat(parts, ".")
end)
setting(3, function(value) return number_of(value, 0) & 0xFFFF end) -- Port
setting(4, function(value) -- AdminPassword
  return parse_code(value) or error("Satel: invalid admin code", 0)
end)
Satel.G[4] = function(object) return code_text(object._f[4]) end
setting(5, function(value) return number_of(value, 1000) end) -- UpdateTime
setting(6, function(value) return (value and value ~= 0) and 1 or 0 end) -- EncryptionEnabled
setting(7, function(value) return tostring(value):sub(1, 12) end) -- EncryptionKey (12 characters)
Satel.G[7] = function(object) return (object._f[7]:gsub(" +$", "")) end

-- ---------------------------------------------------------------------------------------------
-- SatelZone (class 100, a partition): 0 Value, 1 Nr 1-32, 2 UserPassword; methods 0 ArmZone (force
-- arm), 1 DisarmZone; events 0 OnChange, 1 OnArm, 2 OnDisarm.
-- SatelInput (class 101): 0 Value, 1 Nr 1-256; events 0 OnChange, 1 OnSwitchOn, 2 OnSwitchOff.
-- SatelOutput (class 102): 0 Value, 1 Nr 1-256, 2 UserPassword; methods 0 SwitchOn, 1 SwitchOff;
-- events 0 OnChange, 1 OnSwitchOn, 2 OnSwitchOff.
-- Value: 1 / 0, -1 while the panel is not connected. UserPassword "_" (default): the admin code.
-- ---------------------------------------------------------------------------------------------
local function index_of(object)
  return object._f[1] - 1
end

local function send(object, command)
  if not clu.satel_command(command, index_of(object), object._f[2]) then
    clu.log(2, object._name .. ": Nr " .. tostring(object._f[1]) .. " out of range")
  end
end

local function member_class(class_id, on_command, off_command)
  local cls = defclass(class_id, {})
  function cls.init(object)
    object._f[1] = 1
    local list = members[class_id]
    list[#list + 1] = object
  end
  cls.G[0] = function(object)
    if not online() then return -1 end
    return bit_of(bitmaps[class_id], index_of(object))
  end
  cls.S[0] = function() end -- read-only
  cls.S[1] = function(object, value) object._f[1] = (number_of(value, 1) - 1) % 256 + 1 end -- Nr
  if on_command then
    cls.S[2] = function(object, value) object._f[2] = parse_code(value) end -- UserPassword
    cls.G[2] = function(object) return object._f[2] and code_text(object._f[2]) or "default" end
    cls.X[0] = function(object) send(object, on_command) end
    cls.X[1] = function(object) send(object, off_command) end
  end
end

member_class(ZONE, CMD_FORCE_ARM, CMD_DISARM)
member_class(INPUT)
member_class(OUTPUT, CMD_OUTPUTS_ON, CMD_OUTPUTS_OFF)

-- New state of one kind: OnChange, then OnArm / OnSwitchOn or OnDisarm / OnSwitchOff, on every
-- object whose bit changed (also the first state after start: bits already set fire).
local function apply_bitmap(class_id, bitmap)
  local previous = bitmaps[class_id]
  bitmaps[class_id] = bitmap
  local kept = {}
  for _, object in ipairs(members[class_id]) do
    if OBJECTS[object._name] == object then -- not declared again since
      kept[#kept + 1] = object
      local index = index_of(object)
      local now_set = bit_of(bitmap, index)
      if bit_of(previous, index) ~= now_set then
        object:_fire(0)
        object:_fire(now_set == 1 and 1 or 2)
      end
    end
  end
  members[class_id] = kept
end

local KIND_CLASS = { zones = ZONE, inputs = INPUT, outputs = OUTPUT }
local KIND_EVENT = { online = 0, offline = 1, error = 2 }

local function tick()
  if dirty and satel and OBJECTS[satel._name] == satel then
    dirty = false
    local features = satel._f
    clu.satel_config(features[2], features[3], features[4], features[5], features[6] ~= 0, features[7])
  end
  for _ = 1, POLL_PER_TICK do
    local kind, data = clu.satel_poll()
    if not kind then return end
    if KIND_CLASS[kind] then
      apply_bitmap(KIND_CLASS[kind], data)
    elseif satel and OBJECTS[satel._name] == satel then
      satel:_fire(KIND_EVENT[kind])
    end
  end
end
HOOKS.loop[#HOOKS.loop + 1] = tick
HOOKS.close[#HOOKS.close + 1] = function() clu.satel_stop() end
clu.satel_stop() -- a new script set: no connection and no state from the previous one

-- for tests / debugging
__satel = { parse_code = parse_code, code_text = code_text, bit_of = bit_of }
