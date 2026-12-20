-- compat_harness fixture: draws, then spins forever 1 s after init (hang).
function init()
  redraw()
  clock.run(function()
    clock.sleep(1)
    while true do
    end
  end)
end

function redraw()
  screen.clear()
  screen.level(15)
  screen.move(10, 30)
  screen.text("compat fixture")
  screen.update()
end
