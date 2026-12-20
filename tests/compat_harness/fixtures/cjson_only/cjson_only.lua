-- compat_harness fixture: ships only lib/cjson.so (ELF), which does not make
-- the repo Tier 3 (DESIGN §5.13), so it runs and counts.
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
