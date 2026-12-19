-- morns: the morns-wide Lua overrides (ticket #117). weaver.c requires this
-- module once norns' startup (lua/core/startup.lua) has run, before any
-- script loads. Per-module changes live in core/ next to the module they
-- replace; this file holds what has no upstream module of its own.

-- Shell commands from Lua: home paths rewritten, each logged (#116).
require("morns/shell")

local battery = require("core/battery")

--- true on morns (ADR 0022): scripts can detect morns without knowing the
-- platform id, which is _norns.platform() == 7 (PLATFORM_MORNS).
norns.is_morns = true

battery.init()

-- Engine reset and device restart: on norns these run systemctl. Until the
-- engine can restart itself (M2), they only leave a compat record.
_norns.reset = function()
  print("morns: reset requested (not supported yet)")
  _morns.compat_log("reset-requested", "")
end

_norns.restart = function()
  print("morns: restart requested (not supported yet)")
  _morns.compat_log("restart-requested", "")
end

-- Shutdown (SLEEP, or a script): on norns it runs the script's cleanup,
-- saves the state, mutes the DAC and powers off. The engine keeps running
-- in the DAW, so it only leaves a compat record (#116).
norns.shutdown = function()
  print("morns: shutdown requested (not on morns)")
  _morns.compat_log("shutdown-requested", "")
end

-- system.state: restore the instance's saved state when startup is ready,
-- as upstream startup_status.ok did with norns.state.resume (the overlay's
-- core/startup no longer does, #113). The script comes from morns-engine.
for _, status in ipairs({ "ok", "timeout" }) do
  local f = _norns.startup_status[status]
  _norns.startup_status[status] = function(...)
    -- A corrupt system.state must not skip the rest of startup.
    local ok, e = pcall(norns.state.resume)
    if not ok then
      print("morns: system.state not restored: " .. tostring(e))
      _morns.compat_log("state-resume-failed", tostring(e))
    end
    return f(...)
  end
end

return {}
