-- path_translate fixture (ticket #115): Lua sees the virtual norns home.
-- Not run in place: run.sh copies it to <root>/dust/code/foo/foo.lua.
-- Prints one HOME-CHECK line per check; run.sh compares them.
local function check(name, ok, detail)
  print("HOME-CHECK " .. name .. " " .. (ok and "ok" or ("FAIL " .. tostring(detail))))
end

function init()
  check("getenv", os.getenv("HOME") == "/home/we", os.getenv("HOME"))
  check("version", norns.version.update == "260102", norns.version.update)
  check("norns_home", _morns.norns_home == "/home/we", _morns.norns_home)
  check(
    "real_root",
    type(_morns.real_root) == "string" and _morns.real_root:sub(1, 1) == "/",
    _morns.real_root
  )
  check("path_home", _path.home == "/home/we", _path.home)
  -- run.sh installs this file as dust/code/foo/foo.lua (script.lua:155-156).
  local home = _morns.norns_home
  check("state_script", norns.state.script == home .. "/dust/code/foo/foo.lua", norns.state.script)
  check("state_name", norns.state.name == "foo", norns.state.name)
  check("state_data", norns.state.data == home .. "/dust/data/foo/", norns.state.data)

  local f, err = io.open("/home/we/dust/data/x", "w")
  check("io_open", f ~= nil, err)
  if f then
    f:write("written-by-lua\n")
    f:close()
  end
  local r = io.open("/home/we/dust/data/x", "r")
  check("io_read", r ~= nil and r:read("l") == "written-by-lua")
  if r then
    r:close()
  end
  check("os_rename", os.rename("/home/we/dust/data/x", "/home/we/dust/data/y") == true)
  check("os_remove", os.remove("/home/we/dust/data/y") == true)
  f = io.open("/home/we/dust/data/x", "w")
  if f then
    f:write("written-by-lua\n")
    f:close()
  end

  -- Child processes see the real root as HOME and shims/bin first on PATH.
  local p = io.popen('printf %s "$HOME"')
  local child_home = p:read("a")
  p:close()
  check("child_home", child_home == _morns.real_root, child_home)
  p = io.popen('printf %s "$PATH"')
  local child_path = p:read("a")
  p:close()
  check("child_path", child_path:find("/shims/bin:", 1, true) ~= nil, child_path)
  print("HOME-CHECK done")
end
