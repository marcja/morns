-- compat_harness fixture: draws, then os.exit(0) 1 s after init, before
-- the input window ends (early-exit).
function init()
  redraw()
  clock.run(function()
    clock.sleep(1)
    os.exit(0)
  end)
end

function redraw()
  screen.clear()
  screen.level(15)
  screen.move(10, 30)
  screen.text("compat fixture")
  screen.update()
end
