-- lua_clock fixture: metro:stop() stops ticks. A 100 ms metro is stopped from a
-- clock coroutine in the middle of a period (at 275 ms, wall time), then
-- restarted with a count of 3. Prints every tick with its wall time.
local util = require("util")
local PERIOD = 0.1

function init()
  local t0 = util.time()
  local m = metro.init()
  m.event = function(stage)
    print(string.format("TICK %d %.6f", stage, util.time() - t0))
  end
  m.time = PERIOD
  m:start()
  clock.run(function()
    -- Wall time: metros run on CLOCK_MONOTONIC (ADR 0025).
    while util.time() - t0 < 0.275 do
      clock.sleep(0.005)
    end
    m:stop()
    print(string.format("STOPPED %.6f %.3f", util.time() - t0, PERIOD))
    clock.sleep(0.5)
    print(string.format("RESTART %.6f", util.time() - t0))
    m:start(0.02, 3)
    clock.sleep(0.3)
    print("METRO-DONE")
  end)
end
