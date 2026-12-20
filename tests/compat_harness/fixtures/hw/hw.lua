-- compat_harness fixture: fails in init() only because no MIDI device is
-- connected (needs-hardware, N/A; observed lua-error).
function init()
  local m = midi.connect(1)
  print(m.device.name)
  redraw()
end

function redraw()
  screen.clear()
  screen.level(15)
  screen.move(10, 30)
  screen.text("compat fixture")
  screen.update()
end
