-- overlay fixture (ticket #117): records the menu pages system-walk.json
-- visits, the text the WIFI, UPDATE and SLEEP pages draw and any shell
-- command run while one of them is open.
local quiet = { WIFI = true, UPDATE = true, SLEEP = true }
local page = "?"

local function wrap(t, k, label)
  local f = t[k]
  t[k] = function(...)
    if quiet[page] then
      print("SHELL " .. page .. " " .. label .. " " .. tostring((...)))
    end
    return f(...)
  end
end

local function wrap_text(k)
  local f = screen[k]
  screen[k] = function(s)
    if quiet[page] then
      print("TEXT " .. page .. " " .. tostring(s))
    end
    return f(s)
  end
end

function init()
  local set_page = _menu.set_page
  _menu.set_page = function(p)
    page = p
    print("PAGE " .. p)
    return set_page(p)
  end
  wrap(_norns, "system_cmd", "system_cmd")
  wrap(os, "execute", "os.execute")
  wrap(io, "popen", "io.popen")
  wrap_text("text")
  wrap_text("text_center")
  wrap_text("text_right")
end

function redraw()
  screen.clear()
  screen.move(0, 10)
  screen.text("walk")
  screen.update()
end
