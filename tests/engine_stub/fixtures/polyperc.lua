-- engine_stub fixture: an engine script with no SC host (M1, ADR 0033).
-- engine.load completes with no commands, so init() runs; engine.hz and
-- engine.amp are undefined commands that log once each and do nothing.
engine.name = "PolyPerc"

-- The engine report (as startup asks for it) arrives before the load.
local report = _norns.report.engines
_norns.report.engines = function(names, count)
  print("FIXTURE-REPORT " .. count)
  return report(names, count)
end
_norns.report_engines()

function init()
  print("FIXTURE-INIT " .. tostring(engine.name))
  engine.hz(440)
  engine.hz(220)
  engine.amp(0.5)
  print("FIXTURE-TYPE " .. type(engine.load) .. " " .. type(engine.names))
  print("FIXTURE-AFTER")
end
