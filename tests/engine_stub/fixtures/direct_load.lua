-- engine_stub fixture: a script calls engine.load(name, cb) itself, after
-- init(). The callback runs, then engine.<cmd> is a no-op logged once. After
-- a real engine reports commands, an undefined engine.<cmd> is nil again, as
-- on norns.
function init()
  engine.load("Ack", function()
    print("FIXTURE-CB " .. tostring(engine.name))
    engine.trig(1)
    engine.trig(2)
    -- A real engine (M2) reports its commands; then a missing one must raise.
    engine.register_commands({ { "hz", "f" } }, 1)
    local ok = pcall(function()
      engine.amp(0.5)
    end)
    print("FIXTURE-REAL " .. tostring(ok) .. " " .. type(engine.amp) .. " " .. type(engine.hz))
  end)
end
