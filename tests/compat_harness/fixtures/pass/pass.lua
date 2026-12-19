-- compat_harness fixture: passes (init done, no Lua error, lit screen).
local turns = 0

function init()
  redraw()
end

function enc(n, d)
  turns = turns + d
  redraw()
end

function key(n, z)
  redraw()
end

function redraw()
  screen.clear()
  screen.level(15)
  screen.move(10, 30)
  screen.text("compat pass " .. turns)
  screen.update()
end
