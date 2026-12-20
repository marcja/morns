-- compat_harness fixture: tries to write outside its scratch root from a
-- shell command substitution; the sandbox must refuse it.
function init()
  os.execute("echo $(echo escaped > /tmp/morns-compat-escape-exec) >/dev/null")
  print("ESCAPE exec ran")
  redraw()
end

function redraw()
  screen.clear()
  screen.level(15)
  screen.move(10, 30)
  screen.text("compat fixture")
  screen.update()
end
