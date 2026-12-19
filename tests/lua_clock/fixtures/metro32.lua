-- lua_clock fixture: 32 metros at a 10 ms period, counted over 1 s of wall
-- time from their start. metro.init hands out 30 (1..30); 31, 32, 35 and 36
-- belong to the menu and screen (the params menu takes over metro[32] after
-- init), so the other two are the reserved but unused 33 and 34.
local util = require("util")
local NUM, PERIOD = 32, 0.01
local IDS = {}
for i = 1, 30 do
  IDS[i] = i
end
IDS[31], IDS[32] = 33, 34

function init()
  local counts = {}
  local t0 = util.time()
  for i = 1, NUM do
    counts[i] = 0
    local m = metro[IDS[i]]
    m.event = function()
      if util.time() - t0 < 1.0 then
        counts[i] = counts[i] + 1
      end
    end
    m:start(PERIOD, -1, 1)
  end
  clock.run(function()
    while util.time() - t0 < 1.2 do
      clock.sleep(0.05)
    end
    for i = 1, NUM do
      metro[IDS[i]]:stop()
    end
    local lo, hi = math.huge, 0
    for i = 1, NUM do
      lo, hi = math.min(lo, counts[i]), math.max(hi, counts[i])
    end
    print(string.format("METRO32 %d %d", lo, hi))
  end)
end
