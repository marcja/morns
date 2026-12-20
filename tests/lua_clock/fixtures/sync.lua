-- lua_clock fixture: clock.sync(1/4) wakes on the beat grid. Beat 0 is sample
-- frame 0 at 90 BPM, so quarter-beat q is frame q * 8000. Prints the grid
-- anchor at init(), then per wake the counter when Lua called clock.sync, the
-- beat clock.sync returned (the target beat: decision #167), the counter when
-- Lua resumed, and the counter just before and after the schedule call (#160),
-- which bracket the counter the scheduler chose the target from.
local N = 16
-- Other coroutines (the system's) schedule too: brackets are per coroutine.
local bracket = {}
local schedule_sync = _norns.clock_schedule_sync
_norns.clock_schedule_sync = function(id, ...)
  local before = _morns.sample_time()
  schedule_sync(id, ...)
  bracket[id] = { before, _morns.sample_time() }
end
local me

function init()
  local s, b = _morns.sample_time(), clock.get_beats()
  print(string.format("INIT-GRID %.9f %.9f %.3f", s, b, clock.get_tempo()))
  me = clock.run(function()
    for i = 1, N do
      local called = _morns.sample_time()
      local beat = clock.sync(1 / 4)
      print(
        string.format(
          "SYNC %d %.9f %.12f %.9f %.9f %.9f",
          i,
          called,
          beat,
          _morns.sample_time(),
          bracket[me][1],
          bracket[me][2]
        )
      )
    end
    print("SYNC-DONE")
  end)
end
