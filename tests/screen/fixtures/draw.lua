-- tests/screen golden fixture (ticket #113): fixed shapes, drawn once.
-- expected.png is this script's screen as morns-engine draws it.
function redraw()
  screen.clear()
  screen.level(15)
  screen.rect(0, 0, 128, 64)
  screen.stroke()
  screen.level(8)
  screen.move(10, 30)
  screen.text("morns")
  screen.circle(64, 32, 10)
  screen.fill()
  screen.update()
end

function init()
  redraw()
end
