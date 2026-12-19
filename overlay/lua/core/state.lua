-- morns overlay for core/state (norns v2.9.4 lua/core/state.lua), ticket #117.
-- system.state is per instance (DESIGN §5.12): the dust folder is shared, so
-- it lives in the instance root, <virtual home>/system.state, instead of
-- dust/data/system.state. resume restores it (mixer, clock, vports) but never
-- loads or clears a script: morns-engine loads its script itself. morns.lua
-- calls resume when startup is ready, as upstream startup_status.ok did.

-- The upstream file: the first core/state on package.path that is not this one.
local self = debug.getinfo(1, "S").source:gsub("^@", "")
local upstream
for template in package.path:gmatch("[^;]+") do
  local f = template:gsub("%?", "core/state")
  if f ~= self then
    local h = io.open(f, "r")
    if h then
      h:close()
      upstream = f
      break
    end
  end
end
assert(upstream, "morns: upstream core/state.lua not found on package.path")
local state = dofile(upstream)

-- Upstream reads and writes _path.data .. "system.state"; this directory
-- takes the place of _path.data for those two calls only.
state.dir = _path.home .. "/"
state.file = state.dir .. "system.state"

state.resume = function()
  local f = io.open(state.file)
  if f ~= nil then
    io.close(f)
    dofile(state.file)
  end

  -- if previously-saved state.clock.midi_out is a number,
  -- make it a table
  if type(state.clock.midi_out) == "number" then
    state.clock.midi_out = {}
  end

  -- update vports
  midi.update_devices()
  grid.update_devices()
  arc.update_devices()
  hid.update_devices()
end

local save_state = state.save_state
state.save_state = function()
  local data = _path.data
  _path.data = state.dir
  local ok, err = pcall(save_state)
  _path.data = data
  if not ok then
    error(err, 0)
  end
end

return state
