-- lua_clock fixture: a metro with time = 0 must not spin the metro thread.
-- Metro Z (time 0) is clamped to 1 ms; metro B (100 ms) must keep ticking on
-- time beside it. Prints Z's tick count at 1 s of wall time and B's lateness.
local util = require("util")

function init()
  local t0 = util.time()
  local z, zn = metro.init(), 0
  z.event = function()
    zn = zn + 1
  end
  z.time = 0
  z:start()
  local b = metro.init()
  local worst, bn = 0, 0
  b.event = function(stage)
    bn = bn + 1
    local late = (util.time() - t0) - 0.1 * stage
    if late > worst then
      worst = late
    end
  end
  b.time = 0.1
  b:start()
  clock.run(function()
    while util.time() - t0 < 1.0 do
      clock.sleep(0.005)
    end
    print(string.format("METRO-ZERO %d %d %.1f", zn, bn, worst * 1000))
  end)
end
