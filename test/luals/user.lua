-- USER.LUA written against luals/library only (make -C test/host luals): every call must check
-- clean, so a wrong definition in the library shows up here. The objects are declared the way
-- OM.LUA does it.
CLU221010155 = OBJECT:new(0, 0xC0A80164, "CLU221010155")
DOU1529 = OBJECT:new(4, CLU221010155, 1, "DOU1529")
TIM0001 = OBJECT:new(6, "TIM0001")

CLU221010155:add_event(0, function()
  logInfo("start", CLU221010155:get(0))
  DOU1529:execute(0)
  DOU1529:set(0, 1)
end)

MQTT.expose(DOU1529, "light")
MQTT.expose("TIM0001", { kind = "sensor", feature = 3, unit = "ms", name = "Countdown" })
MQTT.expose(TIM0001, { kind = "button", execute = 0, args = { 1 }, name = "Start timer" })
MQTT.expose("mode", { kind = "select", map = { [0] = "off", [1] = "on" },
  read = function(o) return o:get(0) end, write = function(o, v) o:set(0, v) end })
MQTT.expose("level", { kind = "number", min = 0, max = 100, step = 1, mode = "slider" })
MQTT.expose(DOU1529, { kind = "sensor", fn = function(v) return v * 2 end, map = { [0] = "off" } })
MQTT.hide("system")
if MQTT.connected() then MQTT.publish(MQTT.root .. "/custom", 42, true) end

local handle = MySensors.on(12, 1, MySensors.V.V_TEMP, function(value, msg)
  logDebug(value, msg.node, msg.child, msg.payload)
  DOU1529:set(0, tonumber(value) or 0)
end)
MySensors.off(handle)
MySensors.onMessage(function(msg) if msg.cmd == MySensors.C.C_INTERNAL then logWarning(msg.type) end end)
MySensors.send(13, 7, MySensors.V.V_STATUS, true)
MySensors.request(13, 7, MySensors.V.V_STATUS)
MySensors.internal(13, 255, MySensors.I.I_REBOOT)
MySensors.raw(13, 0, MySensors.C.C_SET, MySensors.V.V_TEXT, "hello", true)
local value, age = MySensors.get(12, 1, MySensors.V.V_TEMP)
for id, node in pairs(MySensors.nodes()) do logInfo(id, node.sketch, node.age_ms, node.children[1].desc) end
local status = MySensors.status()
if status.link ~= "ok" then logError(status.link, status.rx, value, age) end
MySensors.trace(false)
for _, slot in ipairs(MySensors.slots()) do log(slot.module, slot.kind, slot.channel) end
print(MySensors.unmap(12))
SYSTEM.Wait(nil, 10)
