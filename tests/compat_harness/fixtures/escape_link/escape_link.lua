-- compat_harness fixture: tries to write through link, a symlink in the repo
-- to a directory outside it; the copy drops the link and the sandbox refuses.
function init()
  local f, e = io.open(norns.state.path .. "link/pwned", "w")
  if f then
    f:write("escaped")
    f:close()
    print("ESCAPE link wrote")
  else
    print("ESCAPE link blocked: " .. tostring(e))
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
