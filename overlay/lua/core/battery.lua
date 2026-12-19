-- morns: core/battery (ticket #117; no upstream module of this name).
-- A plugin has no battery: norns.battery_percent always reads 100 and the
-- low-battery screen (_norns.battery with percent < 5 while discharging in
-- upstream lua/core/norns.lua) never shows. Loaded by morns.lua.

local battery = {}

battery.percent = 100

-- Replaces upstream _norns.battery: ignore the reading, never warn.
battery.handler = function(_percent, _current)
  norns.battery_percent = battery.percent
  norns.battery_current = 0
end

battery.init = function()
  _norns.battery = battery.handler
  battery.handler()
end

return battery
