-- morns overlay for core/engine (norns v2.9.4 lua/core/engine.lua), ticket #118.
-- Runs the upstream file unchanged, then wraps Engine.__index. In M1 there is
-- no SuperCollider host (ADR 0033): the oracle stub (engine/platform/oracle_stub.c)
-- loads every engine with no commands, so engine.<cmd> is undefined. While an
-- unavailable engine is loaded (a name other than "None" with no commands),
-- an undefined engine.<cmd> returns a no-op whose first call logs
-- "<engine>.<cmd>" to the compat log as engine-unavailable; later calls of the
-- same command log nothing. With no engine ("None" or nil), or with a real
-- engine that reported commands, engine.<cmd> stays nil, as on norns.

-- The upstream file: the first core/engine on package.path that is not this one.
local self = debug.getinfo(1, "S").source:gsub("^@", "")
local upstream
for template in package.path:gmatch("[^;]+") do
  local f = template:gsub("%?", "core/engine")
  if f ~= self then
    local h = io.open(f, "r")
    if h then
      h:close()
      upstream = f
      break
    end
  end
end
assert(upstream, "morns: upstream core/engine.lua not found on package.path")
local Engine = dofile(upstream)

local index = Engine.__index
-- "<engine>.<cmd>" -> no-op, so each command logs once per engine.
local unavailable = {}

function Engine.__index(self, idx)
  local v = index(self, idx)
  if v ~= nil or type(idx) ~= "string" then
    return v
  end
  local name = rawget(Engine, "name")
  if name == nil or name == "None" or next(Engine.commands) ~= nil then
    return nil
  end
  local key = name .. "." .. idx
  local f = unavailable[key]
  if f == nil then
    local logged = false
    f = function()
      if not logged then
        logged = true
        _morns.compat_log("engine-unavailable", key)
      end
    end
    unavailable[key] = f
  end
  return f
end

return Engine
