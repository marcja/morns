-- bench lua suite probe (ticket #127): clock.sync jitter, measured from Lua.
--
-- probe.start(done) sets the internal clock to $MORNS_BENCH_BPM (default
-- 240) and runs one coroutine that calls clock.sync(1/16) $MORNS_BENCH_WAKES
-- times (default 1000), after one unmeasured sync that aligns it to the grid.
-- Before each sync it computes the target beat as the clock scheduler does
-- (matron/clocks/clock_scheduler.c, offset 0); after it returns it reads
-- clock.get_beats() again and prints
--   bench-lua: sync <late> <target> <wake>
-- late is the wake minus the target in 48 kHz frames; target and wake are
-- sample counter frames (_morns.sample_time(), read in the same block as the
-- beat), so the suite can tell the block quantization from whole blocks of
-- lateness (excess_blocks, ticket #179). clock.get_beats() is computed
-- from the engine's sample counter at the moment of the call (ADR 0025), so
-- this is when the coroutine actually runs again, not the value the
-- scheduler passes to the resume. The counter moves in 64-frame blocks, so
-- the wake reads the boundary of the block the scheduler saw it in: the
-- number includes that quantization (up to one block) as well as the
-- scheduler's lateness and the Lua event queue's wait. Then it prints
-- "bench-lua: done" and calls done() (the fixture parks its screen state).
local probe = {}

-- The beat and the counter frame, read within one block (the counter steps
-- by 64 frames between blocks; retried if a step falls between the reads).
local function beats_and_frame()
  while true do
    local before = _morns.sample_time()
    local beats = clock.get_beats()
    if _morns.sample_time() == before then
      return beats, math.floor(before * 48000 + 0.5)
    end
  end
end

local FLT_EPSILON = 1.1920928955078125e-07
local SYNC = 1 / 16

function probe.start(done)
  local wakes = tonumber(os.getenv("MORNS_BENCH_WAKES")) or 1000
  local bpm = tonumber(os.getenv("MORNS_BENCH_BPM")) or 240
  params:set("clock_tempo", bpm)
  clock.run(function()
    clock.sync(SYNC)
    for _ = 1, wakes do
      local target = math.ceil((clock.get_beats() + FLT_EPSILON) / SYNC) * SYNC
      clock.sync(SYNC)
      local beats, wake = beats_and_frame()
      local late = (beats - target) * 60 / clock.get_tempo() * 48000
      print(string.format("bench-lua: sync %.1f %.1f %d", late, wake - late, wake))
    end
    print("bench-lua: done")
    if done then
      done()
    end
  end)
end

return probe
