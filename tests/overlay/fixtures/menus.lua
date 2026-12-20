-- overlay fixture (ticket #117): the WIFI, UPDATE and SLEEP pages, the
-- battery handler and _norns.reset/restart, driven from init().
local shell = {}
local function record(kind)
  return function(cmd)
    table.insert(shell, kind .. " " .. tostring(cmd))
  end
end

function init()
  print("HOME " .. _morns.norns_home)
  _norns.system_cmd = record("system_cmd")
  os.execute = record("os.execute")
  io.popen = record("io.popen")
  for _, page in ipairs({ "WIFI", "UPDATE", "SLEEP" }) do
    local texts = {}
    local text, center = screen.text, screen.text_center
    screen.text = function(s)
      table.insert(texts, s)
      return text(s)
    end
    screen.text_center = function(s)
      table.insert(texts, s)
      return center(s)
    end
    local ok, err = pcall(function()
      _menu.set_page(page)
      _menu.redraw()
      _menu.key(3, 1)
      _menu.key(3, 0)
      _menu.penc(2, 1)
      _menu.penc(3, -1)
      _menu.redraw()
    end)
    screen.text, screen.text_center = text, center
    print(string.format("PAGE %s ok=%s err=%s text=%s", page, ok, err, table.concat(texts, "|")))
  end
  _menu.set_page("HOME")
  print("SHELL " .. #shell .. " " .. table.concat(shell, "|"))

  -- A low, discharging battery: no warning screen, still 100%.
  local update = screen.update
  _norns.battery(3, -500)
  print("BATTERY " .. norns.battery_percent .. " warning=" .. tostring(screen.update ~= update))

  _norns.restart()
  _norns.reset()
  print("RESTART returned script=" .. norns.state.name)
end
