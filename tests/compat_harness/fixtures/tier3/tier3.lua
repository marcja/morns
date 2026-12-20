-- compat_harness fixture: would pass, but ships a .scx (Tier 3, never run).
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
