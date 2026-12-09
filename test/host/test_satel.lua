-- Host test for components/clu_satel/satel.lua (GATE ALARM Satel / SatelZone / SatelInput /
-- SatelOutput) with a Lua stub of the C __clu table. Usage: lua5.3 test_satel.lua
local here = arg[0]:match("(.*/)") or "./"
local failures = 0
local function check(name, cond)
  print((cond and "ok   " or "FAIL ") .. name)
  if not cond then failures = failures + 1 end
end

-- ---- stub of the C side ------------------------------------------------------
local configs, commands, inbox, logs = {}, {}, {}, {}
local stops, clock = 0, 0
local status = { online = false, last_error = 0 }
local storage = os.tmpname()
os.remove(storage)

__clu = {
  root = here .. "fixtures",
  storage = storage,
  sn = 221010155,
  gate = true,
  new = function() end,
  get = function() return false end,
  set = function() return false end,
  execute = function() end,
  log = function(_, message) logs[#logs + 1] = message end,
  loop = function() end,
  init = function() end,
  wait = function() end,
  report = function() end,
  millis = function() return clock end,
  remote = function() end,
  satel_config = function(ip, port, admin, update_ms, encrypted, key)
    configs[#configs + 1] = { ip = ip, port = port, admin = admin, update_ms = update_ms, encrypted = encrypted, key = key }
  end,
  satel_stop = function() stops = stops + 1 end,
  satel_command = function(command, index, code)
    if (command == 0xA0 or command == 0x84) and index >= 32 then return false end
    commands[#commands + 1] = { command = command, index = index, code = code }
    return true
  end,
  satel_status = function() return status.online, status.last_error end,
  satel_poll = function()
    local message = table.remove(inbox, 1)
    if message then return table.unpack(message, 1, 2) end
  end,
}

assert(loadfile(here .. "../../components/clu_lua/prelude.lua"))()
assert(loadfile(here .. "../../components/clu_lua/objects.lua"))()
assert(loadfile(here .. "../../components/clu_satel/satel.lua"))()
__clu = nil
local S = __satel

local function run(count)
  for _ = 1, count or 1 do
    clock = clock + 10
    SYSTEM.Loop()
  end
end

local function bitmap(size, ...)
  local bytes = {}
  for i = 1, size do bytes[i] = 0 end
  for _, number in ipairs({ ... }) do
    local index = number - 1
    bytes[index // 8 + 1] = bytes[index // 8 + 1] | (1 << (index % 8))
  end
  return string.char(table.unpack(bytes))
end

check("loading stops a connection of the previous scripts", stops == 1)

-- ---- codes -------------------------------------------------------------------
check("code: digits padded with f", S.parse_code("1234") == "1234ffffffffffff" and S.code_text("1234ffffffffffff") == "1234")
check("code: '_', not hex, all f -> nil (admin code)", S.parse_code("_") == nil and S.parse_code("12x") == nil
  and S.parse_code("") == nil and S.parse_code("FFFF") == nil)
check("code: longer than 16 -> error", not pcall(S.parse_code, "12345678901234567"))
check("bit_of: LSB first, missing bytes 0", S.bit_of("\1\128", 0) == 1 and S.bit_of("\1\128", 15) == 1
  and S.bit_of("\1\128", 1) == 0 and S.bit_of("", 200) == 0)

-- ---- OM.LUA of a GATE ALARM ----------------------------------------------------
CLU900000006 = GATE:new(5000, 0xC0A8016B, 0xFFFFFF00, 0xC0A8016C, "", "")
SAT0001 = GATE:new(103, "SAT0001")
SAT0002 = GATE:new(100, "SAT0002") -- SatelZone (partition)
SAT0003 = GATE:new(101, "SAT0003") -- SatelInput
SAT0004 = GATE:new(101, "SAT0004")
SAT0005 = GATE:new(102, "SAT0005") -- SatelOutput
check("a second Satel object: error", not pcall(GATE.new, GATE, 103, "SAT0009"))
check("Satel declared again under its own name is fine", pcall(GATE.new, GATE, 103, "SAT0001"))
SAT0001 = __objects.SAT0001

check("Satel defaults", SAT0001:get(2) == "0.0.0.0" and SAT0001:get(3) == 7094 and SAT0001:get(4) == "1111"
  and SAT0001:get(5) == 1000 and SAT0001:get(6) == 0 and SAT0001:get(7) == "satel")
check("not connected: State 0, LastError 0, Value -1", SAT0001:get(0) == 0 and SAT0001:get(1) == 0
  and SAT0002:get(0) == -1 and SAT0003:get(0) == -1 and SAT0005:get(0) == -1)
check("member defaults: Nr 1, UserPassword default", SAT0002:get(1) == 1 and SAT0005:get(2) == "default")

local events = {}
local function record(object, index, name)
  object:add_event(index, function() events[#events + 1] = name end)
end
record(SAT0001, 0, "connected")
record(SAT0001, 1, "disconnected")
record(SAT0001, 2, "error")
record(SAT0002, 0, "zone change")
record(SAT0002, 1, "zone arm")
record(SAT0002, 2, "zone disarm")
record(SAT0003, 0, "input3 change")
record(SAT0003, 1, "input3 on")
record(SAT0003, 2, "input3 off")
record(SAT0004, 1, "input4 on")
record(SAT0005, 1, "output on")
record(SAT0005, 2, "output off")

function OnInit()
  SAT0001:set(2, "192.168.1.50")
  SAT0001:set(3, 7095)
  SAT0001:set(4, "5678")
  SAT0001:set(5, 2000)
  SAT0001:set(6, 1)
  SAT0001:set(7, "0123456789abcdef")
  SAT0002:set(1, 3)
  SAT0003:set(1, 1)
  SAT0004:set(1, 256)
  SAT0005:set(1, 10)
  SAT0005:set(2, "4321")
end
CLU900000006:add_event(0, OnInit)
SYSTEM.Init()
check("no settings pushed before SYSTEM.Loop", #configs == 0)
run()
local config = configs[#configs]
check("settings pushed once at SYSTEM.Loop", #configs == 1 and config.ip == "192.168.1.50" and config.port == 7095
  and config.admin == "5678ffffffffffff" and config.update_ms == 2000 and config.encrypted == true
  and config.key == "0123456789ab")
run()
check("unchanged settings not pushed again", #configs == 1)
check("Satel getters", SAT0001:get(4) == "5678" and SAT0001:get(7) == "0123456789ab" and SAT0001:get(6) == 1)

SAT0001:set(2, "300.1.1.1")
SAT0001:set(2, "not an ip")
check("invalid IP ignored", SAT0001:get(2) == "192.168.1.50")
check("invalid admin code: error", not pcall(SAT0001.set, SAT0001, 4, "_"))
check("admin code over 16 digits: error", not pcall(SAT0001.set, SAT0001, 4, "12345678901234567"))
SAT0001:execute(5, 3000) -- SetUpdateTime (call="set" method)
run()
check("SetUpdateTime pushes the settings", #configs == 2 and configs[2].update_ms == 3000)
SAT0001:set(0, 1)
check("State read-only", SAT0001:get(0) == 0)

-- ---- connection and state ------------------------------------------------------
status.online = true
inbox[#inbox + 1] = { "online" }
inbox[#inbox + 1] = { "inputs", bitmap(32, 1, 256) }
inbox[#inbox + 1] = { "zones", bitmap(4, 3) }
inbox[#inbox + 1] = { "outputs", bitmap(32) }
run()
check("first state: OnConnected, then the bits already set fire", table.concat(events, ",") ==
  "connected,input3 change,input3 on,input4 on,zone change,zone arm")
check("Value from the bitmaps", SAT0001:get(0) == 1 and SAT0003:get(0) == 1 and SAT0004:get(0) == 1
  and SAT0002:get(0) == 1 and SAT0005:get(0) == 0)

events = {}
inbox[#inbox + 1] = { "inputs", bitmap(32, 256) }
inbox[#inbox + 1] = { "outputs", bitmap(32, 10) }
run()
check("changes: OnChange + OnSwitchOff / OnSwitchOn, unchanged objects quiet",
  table.concat(events, ",") == "input3 change,input3 off,output on")

events = {}
status.last_error = 1
inbox[#inbox + 1] = { "error", 1 }
run()
check("command result: OnError, LastError", events[1] == "error" and SAT0001:get(1) == 1)

-- ---- commands --------------------------------------------------------------------
SAT0002:execute(0)
SAT0002:execute(1)
SAT0005:execute(0)
SAT0005:execute(1)
check("ArmZone / DisarmZone: force arm A0 / disarm 84 on partition Nr - 1 with the admin code",
  commands[1].command == 0xA0 and commands[1].index == 2 and commands[1].code == nil
  and commands[2].command == 0x84)
check("SwitchOn / SwitchOff: 88 / 89 on output Nr - 1 with the user code", commands[3].command == 0x88
  and commands[3].index == 9 and commands[3].code == "4321ffffffffffff" and commands[4].command == 0x89)
SAT0005:set(2, "_")
SAT0005:execute(0)
check("UserPassword '_': the admin code, shown as default", commands[5].code == nil and SAT0005:get(2) == "default")
check("UserPassword over 16 digits: error", not pcall(SAT0005.set, SAT0005, 2, "12345678901234567"))
SAT0002:set(1, 40)
SAT0002:execute(0)
check("partition Nr over 32: not sent, logged", #commands == 5 and logs[#logs]:find("out of range", 1, true))
SAT0002:set(1, 257)
check("Nr kept in one byte (257 -> 1)", SAT0002:get(1) == 1)

-- ---- disconnect, reload --------------------------------------------------------
events = {}
status.online = false
inbox[#inbox + 1] = { "offline" }
run()
check("OnDisconnected; Value -1 again", events[1] == "disconnected" and SAT0003:get(0) == -1 and SAT0001:get(0) == 0)
SAT0003b = GATE:new(101, "SAT0003") -- declared again: the old object no longer fires
events = {}
status.online = true
inbox[#inbox + 1] = { "inputs", bitmap(32, 1) }
run()
check("a replaced object gets no events", #events == 0)
__shutdown()
check("close hook stops the connection", stops == 2)

print(failures == 0 and "\nPASSED (0 failures)" or ("\nFAILED (" .. failures .. " failures)"))
os.remove(storage)
os.exit(failures == 0 and 0 or 1)
