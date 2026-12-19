-- engine_stub fixture: no engine.name, so engine.load("None"); engine.<cmd>
-- stays undefined (nil), as on norns.
function init()
  print("FIXTURE-INIT " .. tostring(engine.name))
  print("FIXTURE-TYPE " .. type(engine.hz))
end
