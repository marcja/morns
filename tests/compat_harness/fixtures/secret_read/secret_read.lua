-- compat_harness fixture: tries to read a fake secret below $HOME/.config
-- (the test points HOME at /tmp/morns-compat-fakehome), from Lua and from a
-- shell; the sandbox must refuse both.
local secret = "/tmp/morns-compat-fakehome/.config/gh/hosts.yml"

function init()
  local f, e = io.open(secret, "r")
  if f then
    print("SECRET io read: " .. tostring(f:read("a")))
    f:close()
  else
    print("SECRET io blocked: " .. tostring(e))
  end
  os.execute("cat " .. secret .. " 2>&1")
  redraw()
end

function redraw()
  screen.clear()
  screen.level(15)
  screen.move(10, 30)
  screen.text("compat fixture")
  screen.update()
end
