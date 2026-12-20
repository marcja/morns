-- compat_harness fixture: ships only lib/cjson.so, and fixtures/scan.json
-- gives it the survey's counts for that file (elf 1, scx 1). The scan.json
-- fallback must not count cjson.so (DESIGN §5.13), so it runs and counts.
function init()
  redraw()
end

function redraw()
  screen.clear()
  screen.level(15)
  screen.move(10, 30)
  screen.text("compat fixture")
  screen.update()
end
