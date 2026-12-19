-- lua_clock fixture: clock.sleep(1) started inside init() completes. Prints the
-- sample counter before the sleep and the clock time clock.sleep returns (the
-- counter in seconds when the scheduler woke the coroutine).
function init()
  clock.run(function()
    local before = _morns.sample_time()
    local woke = clock.sleep(1)
    print(string.format("SLEEP-DONE %.9f %.9f %.9f", before, woke, _morns.sample_time()))
  end)
  print("INIT-RETURNED")
end
