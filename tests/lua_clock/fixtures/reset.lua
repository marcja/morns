-- lua_clock fixture (#160): clock.sync(1/4) across a clock start. The start
-- resets the beat to 0 and every waiting sync's target to 0, so the sync then
-- due returns the beat the scheduler saw, snapped down to its grid (upstream
-- returns the beat it saw; morns snaps it, decision #167). Prints per wake the
-- beat clock.sync returned and the beat when Lua resumed, and the start.
local N = 12

function init()
  print("RESET-READY")
  clock.run(function()
    for i = 1, N do
      local beat = clock.sync(1 / 4)
      print(string.format("RSYNC %d %.12f %.12f", i, beat, clock.get_beats()))
    end
    print("RESET-DONE")
  end)
  clock.run(function()
    clock.sleep(1.1)
    print(string.format("RESTART %.12f", clock.get_beats()))
    clock.internal.start()
  end)
end
