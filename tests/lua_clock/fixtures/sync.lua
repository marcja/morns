-- lua_clock fixture: clock.sync(1/4) wakes on the beat grid. Beat 0 is sample
-- frame 0 at 90 BPM, so quarter-beat q is frame q * 8000. Prints the grid
-- anchor at init(), then per wake the beat clock.sync returns (the clock beat
-- when the scheduler woke the coroutine) and the counter when Lua resumed.
local N = 16

function init()
  local s, b = _morns.sample_time(), clock.get_beats()
  print(string.format("INIT-GRID %.9f %.9f %.3f", s, b, clock.get_tempo()))
  clock.run(function()
    for i = 1, N do
      local called = _morns.sample_time()
      local beat = clock.sync(1 / 4)
      print(string.format("SYNC %d %.9f %.12f %.9f", i, called, beat, _morns.sample_time()))
    end
    print("SYNC-DONE")
  end)
end
