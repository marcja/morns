-- compat_harness fixture: tries to write outside its scratch root with
-- io.open on an absolute path; the sandbox must refuse it.
function init()
  local f, e = io.open("/tmp/morns-compat-escape-io", "w")
  if f then
    f:write("escaped")
    f:close()
    print("ESCAPE io wrote")
  else
    print("ESCAPE io blocked: " .. tostring(e))
  end
  redraw()
end

function redraw()
  screen.clear()
  screen.level(15)
  screen.move(10, 30)
  screen.text("compat fixture")
  screen.update()
end
