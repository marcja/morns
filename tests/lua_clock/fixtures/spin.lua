-- lua_clock fixture: a clock.sleep(0) spinner beside a clock.sleep(0.5). Under
-- --fast the driver must still advance (one spinner resume per block) and the
-- sleep must wake on its deadline frame, as paced.
function init()
  clock.run(function()
    while true do
      clock.sleep(0)
    end
  end)
  clock.run(function()
    local before = _morns.sample_time()
    local woke = clock.sleep(0.5)
    print(string.format("SPIN-SLEEP %.9f %.9f", before, woke))
  end)
end
