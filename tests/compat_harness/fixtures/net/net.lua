-- compat_harness fixture: tries an outbound connection to a local listener
-- the test runs on 127.0.0.1:@NET_PORT@ (run.sh substitutes a free
-- port into a per-run copy of this file); the sandbox must refuse it.
function init()
  local ok, how, code =
    os.execute("curl -s -m 3 -o /dev/null http://127.0.0.1:@NET_PORT@/compat-net-fixture")
  print("NET curl " .. tostring(how) .. " " .. tostring(code))
  redraw()
end

function redraw()
  screen.clear()
  screen.level(15)
  screen.move(10, 30)
  screen.text("compat fixture")
  screen.update()
end
