-- lua_clock fixture (#160): two sleeps due two blocks apart, the later one
-- scheduled first (so it holds the lower scheduler slot). The test stops the
-- engine across both deadlines, so one poll finds both due: Lua must resume
-- them in due order, each with its own deadline. Prints a start marker, then
-- per wake its name and the clock time clock.sleep returned.
function init()
  local t = _morns.sample_time()
  clock.run(function()
    local woke = clock.sleep(0.9 + 128 / 48000)
    print(string.format("ORDER late %.9f %.12f", t, woke))
  end)
  clock.run(function()
    local woke = clock.sleep(0.9)
    print(string.format("ORDER early %.9f %.12f", t, woke))
  end)
  print(string.format("ORDER-START %.9f", t))
end
