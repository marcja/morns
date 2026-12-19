-- morns overlay for core/menu/reset (norns v2.9.4 lua/core/menu/reset.lua), ticket #116.
-- Runs the upstream page; K3 also removes the instance's system.state. Upstream
-- runs "rm ~/dust/data/system.state", but on morns the state lives in the
-- instance root (core/state.lua), so that rm finds nothing. The rest of K3
-- (rm system.pset, favorites, enabled_mods, display settings, _norns.reset)
-- runs as upstream.

local state = require("core/state")
local m = require("morns/upstream")("core/menu/reset")

local key = m.key
m.key = function(n, z)
  if n == 3 and z == 1 then
    os.remove(state.file)
  end
  return key(n, z)
end

return m
