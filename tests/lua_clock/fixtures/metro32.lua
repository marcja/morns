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
  local counts, first, lag, due = {}, {}, {}, {}
  local t0 = util.time()
  for i = 1, NUM do
    counts[i] = 0
    local m = metro[IDS[i]]
    m.event = function(stage)
      local now = util.time() - t0
      if now < 1.0 then
        counts[i] = counts[i] + 1
      end
      -- Diagnostics: when the first tick arrived, and the worst lag of a
      -- tick behind its due time t0 + stage * PERIOD.
      if stage * PERIOD <= 1.0 then
        due[i] = (due[i] or 0) + 1
      end
      first[i] = first[i] or now
      lag[i] = math.max(lag[i] or 0, now - stage * PERIOD)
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
    local worst = 1
    for i = 1, NUM do
      if counts[i] < counts[worst] then
        worst = i
      end
    end
    print(string.format("METRO32 %d %d", lo, hi))
    print(
      string.format(
        "METRO32-WORST id %d: %d ticks due in 1 s arrived by 1.2 s; first tick %.1f ms, max lag %.1f ms",
        IDS[worst],
        due[worst] or 0,
        (first[worst] or 0) * 1000,
        (lag[worst] or 0) * 1000
      )
    )
  end)
end
