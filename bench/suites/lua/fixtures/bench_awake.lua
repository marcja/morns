-- bench_awake: the bench lua suite's awake scenario (ticket #127). The suite
-- copies this file and lib/bench_probe.lua into awake's own directory, so
-- awake.lua runs unmodified with its includes resolving as usual; this only
-- adds the probe after awake's init(). When the probe is done it stops and
-- resets awake's transport (no playhead) and redraws, so the final screen
-- does not depend on where the run ends.
dofile(norns.state.path .. "awake.lua")
local probe = include("lib/bench_probe")

local awake_init = init
function init()
  awake_init()
  probe.start(function()
    clock.transport.stop()
    clock.transport.reset()
    redraw()
  end)
end
