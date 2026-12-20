-- lua_clock fixture (#148): a 10 ms metro, run paced and --fast. It starts from
-- a clock coroutine 0.1 s after init(), so under --fast the start runs while
-- the driver is held at the clock resume's frame and the counter Lua reads is
-- the one the metro's deadlines count from. Prints the counter at the start
-- and at each tick.
local N = 40

function init()
  clock.run(function()
    clock.sleep(0.1)
    local m = metro.init()
    m.time = 0.01
    m.count = N
    m.event = function(stage)
      print(string.format("MTICK %d %.9f", stage, _morns.sample_time()))
    end
    print(string.format("MSTART %.9f", _morns.sample_time()))
    m:start()
  end)
end
