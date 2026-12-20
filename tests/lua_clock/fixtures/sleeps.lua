-- lua_clock fixture (#160): clock.sleep(0.1) sixteen times in a row. Prints a
-- start marker at init(), then per wake the clock time clock.sleep returned
-- (the deadline: decision #167), the counter when Lua resumed, and the counter
-- just before and after the schedule call, which bracket the counter the
-- scheduler added 0.1 s to.
local N = 16
-- Other coroutines (the system's) schedule too: brackets are per coroutine.
local bracket = {}
local schedule_sleep = _norns.clock_schedule_sleep
_norns.clock_schedule_sleep = function(id, ...)
  local before = _morns.sample_time()
  schedule_sleep(id, ...)
  bracket[id] = { before, _morns.sample_time() }
end
local me

function init()
  print(string.format("SLEEPS-START %.9f", _morns.sample_time()))
  me = clock.run(function()
    for i = 1, N do
      local woke = clock.sleep(0.1)
      print(
        string.format(
          "SLEEP %d %.12f %.9f %.9f %.9f",
          i,
          woke,
          _morns.sample_time(),
          bracket[me][1],
          bracket[me][2]
        )
      )
    end
    print("SLEEPS-DONE")
  end)
end
